// link_stats.cpp -- see link_stats.h.
#include "link_stats.h"
#include "bonds.h"
#include "rf_link.h"
#include <string.h>

struct Gap {
	uint32_t start;
	uint16_t duration;
	uint8_t channel, rssi, misses, repeats;
};

struct Link4Band {
	uint32_t polls, fresh;
	uint8_t channel;
};
struct LsSlot {
	uint32_t attempts, timeouts, crc, retries, saves, episodes,
		lastFreezeEnd, signalN, changes;
	uint64_t signalSum;
	uint8_t weakest, strongest;
	Link4Band bands[5];
	Gap trace[8];
	uint32_t cycles[4], recoveries;
	uint32_t slips, slipMax, queued, ageMax, overflow, faults;
	uint64_t ages;
	uint32_t lastUsb;
	uint16_t usbWorst, usbFreezes;
	uint8_t head, count, lastChannel, lastRssi, lastEngine;
	bool haveUsb;
	uint32_t lastReplyMs, lastFreshMs, lastPollMs;
	bool haveReply, haveFresh, late, handoff;
	uint16_t gapsLong, gapsLate, gapsStale, gapsHop;
	uint16_t misses, repeats;
	// the second being counted
	uint16_t secPolls, secReplies, secWorst;
	uint8_t secStut, secFrz;
	bool secConn;
	// the last LS_WINDOW_S closed seconds
	uint16_t rPolls[LS_WINDOW_S], rReplies[LS_WINDOW_S],
		rWorst[LS_WINDOW_S];
	uint8_t rStut[LS_WINDOW_S], rFrz[LS_WINDOW_S], rConn[LS_WINDOW_S];
	// since reset
	uint32_t totStut, totFrz, totConnSec;
	uint16_t totWorst;
};

struct LsMove {
	uint32_t ms;
	uint8_t from, to, cause;
	bool ok;
	uint16_t before,
		after; // stutters in the minute before / after (LS_AFTER_*)
	uint8_t beforeConn, afterConn; // connected seconds those counts cover
};
#define LS_AFTER_PENDING 0xFFFFu // the minute after hasn't passed yet
#define LS_AFTER_CUT 0xFFFEu // another move came first: no clean "after"

static LsSlot s_slot[NSLOT];
static uint8_t s_pos = 0; // next ring index to write
static uint32_t s_secStartMs = 0, s_resetMs = 0;
static bool s_started = false;
// all controllers together, for the move log's before/after
static uint8_t s_gStut[LS_WINDOW_S], s_gConn[LS_WINDOW_S];
static LsMove s_log[LS_LOG_MAX];
static uint8_t s_logN = 0, s_logHead = 0; // s_logHead = next write index

void link3Fault(uint8_t slot)
{
	++s_slot[slot].faults;
}

void link3Overflow(uint8_t slot)
{
	++s_slot[slot].overflow;
}

void link3Launch(uint8_t slot, uint32_t slip)
{
	LsSlot &s = s_slot[slot];
	if (slip)
		++s.slips;
	if (slip > s.slipMax)
		s.slipMax = slip;
}

void link3Queued(uint8_t slot, uint32_t age)
{
	LsSlot &s = s_slot[slot];
	++s.queued;
	s.ages += age;
	if (age > s.ageMax)
		s.ageMax = age;
}

static uint16_t sat16(uint32_t v)
{
	return v > 0xFFFFu ? 0xFFFFu : (uint16_t)v;
}

static void increment(uint16_t &n)
{
	if (n < 0xFFFFu)
		n++;
}

void linkStatsHandoff(uint8_t mask)
{
	for (unsigned k = 0; k < NSLOT; ++k)
		if (mask & (1u << k))
			s_slot[k].handoff = true;
}

// Streaming HID modes check endpoint readiness before queuing input.
// This measures gaps producing reports, not host receipt or display time.
void linkStatsUsbQueued(uint8_t slot, uint32_t now)
{
	if (slot >= NSLOT)
		return;
	LsSlot &s = s_slot[slot];
	if (!s.haveFresh)
		return;
	const uint32_t gap = now - s.lastUsb;
	if (s.haveUsb) {
		if (gap > s.usbWorst)
			s.usbWorst = sat16(gap);
		if (gap >= LS_FREEZE_MS)
			increment(s.usbFreezes);
	}
	s.haveUsb = true;
	s.lastUsb = now;
}

// Count physical E3 attempts separately from logical poll cycles.
// Ignore searches for powered-off controllers and relay traffic.
void link4Attempt(uint8_t slot, uint8_t ch, bool timeout, bool crc, bool retry,
		  bool fresh, uint32_t now, uint8_t rssi)
{
	if (slot >= NSLOT)
		return;
	auto &s = s_slot[slot];
	if (!fresh && (!s.haveFresh || now - s.lastFreshMs >= 1000u))
		return;
	s.attempts++;
	s.timeouts += timeout;
	s.crc += crc;
	if (!timeout)
		transport::stats().slot[slot].evidence.sample(rssi, crc);
	s.retries += retry;
	s.saves += retry && fresh;
	if (fresh) {
		const uint8_t db = g_linkRssi[slot];
		if (db) {
			s.signalSum += db;
			s.signalN++;
			if (db > s.weakest)
				s.weakest = db;
			if (!s.strongest || db < s.strongest)
				s.strongest = db;
		}
		if (s.haveFresh && s.lastChannel != ch)
			s.changes++;
	}
	for (auto &b : s.bands) {
		if (b.channel && b.channel != ch)
			continue;
		b.channel = ch;
		b.polls += !retry;
		b.fresh += fresh;
		break;
	}
}

bool linkStatsPoll(uint8_t slot, bool replied, bool fresh, uint32_t now,
		   uint8_t channel, PollMode mode, bool recovery)
{
	if (slot >= NSLOT)
		return false;
	LsSlot &s = s_slot[slot];
	// Include outages after the first input, but exclude time on
	// the dock waiting for the controller to power up.
	if (s.haveFresh || fresh) {
		s.cycles[mode]++;
		transport::stats().slot[slot].observe(channel);
		if (recovery)
			s.recoveries++;
	}
	if (replied || (s.haveReply && now - s.lastReplyMs < LS_GAP_MAX_MS))
		s.secPolls++;
	if (replied) {
		s.secReplies++;
		s.secConn = true;
		s.haveReply = true;
		s.lastReplyMs = now;
	}

	// A stalled loop (e.g. flash erase) can look like RF loss. Don't
	// trade channels on a gap when we weren't polling the controller.
	if (s.haveFresh && now - s.lastPollMs >= LS_STUTTER_MS)
		s.late = true;
	s.lastPollMs = now;
	if (!fresh) {
		increment(replied ? s.repeats : s.misses);
		return false;
	}
	bool loss = false;
	const uint32_t gap = now - s.lastFreshMs;
	if (s.haveFresh && gap >= LS_GAP_MAX_MS) {
		// This also includes intentional power cycles.
		increment(s.gapsLong);
	} else if (s.haveFresh && gap >= LS_STUTTER_MS) {
		if (s.secStut < 0xFF)
			s.secStut++;
		if (gap >= LS_FREEZE_MS && s.secFrz < 0xFF) {
			s.secFrz++;
			if (!s.episodes ||
			    s.lastFreshMs - s.lastFreezeEnd >= 2000u)
				s.episodes++;
			s.lastFreezeEnd = now;
		}
		if (gap > s.secWorst)
			s.secWorst = (uint16_t)gap;
		if (s.handoff)
			increment(s.gapsHop);
		else if (s.late)
			increment(s.gapsLate);
		else if (s.repeats >= s.misses)
			increment(s.gapsStale);
		else
			loss = true;
	}
	// Save signal at the last fresh input, before recovery updates it.
	if (s.haveFresh && gap >= LS_FREEZE_MS) {
		Gap &g = s.trace[s.head];
		g.start = (s.lastFreshMs - s_resetMs) / 1000u;
		g.duration = sat16(gap);
		g.channel = s.lastChannel;
		g.rssi = s.lastRssi;
		g.misses = s.misses > 255 ? 255 : s.misses;
		g.repeats = s.repeats > 255 ? 255 : s.repeats;
		s.head = (s.head + 1u) % 8u;
		if (s.count < 8)
			s.count++;
	}
	s.lastChannel = channel;
	s.lastRssi = g_linkRssi[slot];
	s.lastEngine = (uint8_t)mode + 1u;
	s.lastFreshMs = now;
	s.haveFresh = true;
	s.late = s.handoff = false;
	s.misses = s.repeats = 0;
	return loss;
}

static uint16_t windowStutters(uint8_t *connOut)
{
	uint32_t st = 0;
	uint8_t conn = 0;
	for (unsigned i = 0; i < LS_WINDOW_S; i++) {
		st += s_gStut[i];
		conn += s_gConn[i] ? 1 : 0;
	}
	if (connOut)
		*connOut = conn;
	return sat16(st);
}

uint16_t linkStatsRecentStutters()
{
	return windowStutters(nullptr);
}

static void closeSecond()
{
	uint16_t gst = 0;
	bool gconn = false;
	for (int k = 0; k < NSLOT; k++) {
		LsSlot &s = s_slot[k];
		s.rPolls[s_pos] = s.secPolls;
		s.rReplies[s_pos] = s.secReplies;
		s.rWorst[s_pos] = s.secWorst;
		s.rStut[s_pos] = s.secStut;
		s.rFrz[s_pos] = s.secFrz;
		s.rConn[s_pos] = s.secConn ? 1 : 0;
		s.totStut += s.secStut;
		s.totFrz += s.secFrz;
		if (s.secConn)
			s.totConnSec++;
		if (s.secWorst > s.totWorst)
			s.totWorst = s.secWorst;
		gst += s.secStut;
		gconn |= s.secConn;
		s.secPolls = s.secReplies = s.secWorst = 0;
		s.secStut = s.secFrz = 0;
		s.secConn = false;
	}
	s_gStut[s_pos] = gst > 0xFF ? 0xFF : (uint8_t)gst;
	s_gConn[s_pos] = gconn ? 1 : 0;
	s_pos = (uint8_t)((s_pos + 1) % LS_WINDOW_S);
}

void linkStatsTick(uint32_t now)
{
	if (!s_started) {
		s_started = true;
		s_secStartMs = s_resetMs = now;
		return;
	}
	// catch up on missed seconds, but never spin: past a whole window everything is stale anyway
	for (unsigned n = 0; now - s_secStartMs >= 1000u; n++) {
		if (n < LS_WINDOW_S)
			closeSecond();
		s_secStartMs += 1000u;
	}
	// fill in "after" once a logged move has had its minute
	for (unsigned i = 0; i < s_logN; i++) {
		LsMove &m = s_log[i];
		if (m.after == LS_AFTER_PENDING &&
		    now - m.ms >= LS_WINDOW_S * 1000u)
			m.after = windowStutters(&m.afterConn);
	}
}

void linkStatsReset(uint32_t now)
{
	for (auto &slot : transport::stats().slot)
		slot = transport::Timeline();
	auto &st = transport::stats();
	st.irq = st.watchdog = st.beacons = st.scans = st.urgent =
		st.deferrals = 0;
	memset(s_slot, 0, sizeof s_slot);
	memset(s_gStut, 0, sizeof s_gStut);
	memset(s_gConn, 0, sizeof s_gConn);
	s_logN = s_logHead = 0;
	s_pos = 0;
	s_secStartMs = s_resetMs = now;
	s_started = true;
}

void linkStatsLogMove(uint8_t from, uint8_t to, uint8_t cause, bool ok,
		      uint32_t now)
{
	// an earlier move still waiting for its "after" minute is overtaken: this move changes the channel again
	for (unsigned i = 0; i < s_logN; i++)
		if (s_log[i].after == LS_AFTER_PENDING)
			s_log[i].after = LS_AFTER_CUT;
	LsMove &m = s_log[s_logHead];
	m.ms = now;
	m.from = from;
	m.to = to;
	m.cause = cause;
	m.ok = ok;
	m.before = windowStutters(&m.beforeConn);
	// a rolled-back move stays on the old channel, so there is no "after" for it to measure
	m.after = ok ? LS_AFTER_PENDING : LS_AFTER_CUT;
	m.afterConn = 0;
	s_logHead = (uint8_t)((s_logHead + 1) % LS_LOG_MAX);
	if (s_logN < LS_LOG_MAX)
		s_logN++;
}

static uint8_t *put16(uint8_t *q, uint16_t v)
{
	*q++ = (uint8_t)v;
	*q++ = (uint8_t)(v >> 8);
	return q;
}
static uint8_t *put32(uint8_t *q, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		*q++ = (uint8_t)(v >> (8 * i));
	return q;
}

uint8_t g_lastSession[LS_RECORD_LEN];

// Separate 0xB6 read keeps 0xB5 below the vendor FIFO limit.
void linkStatsTrace(uint8_t *out, uint8_t slot)
{
	const LsSlot &s = s_slot[slot];
	memset(out, 0, LS_TRACE_LEN);
	out[0] = 4;
	out[1] = s.count;
	put16(out + 2, s.usbWorst);
	put16(out + 4, s.usbFreezes);
	out[6] = s.haveUsb;
	uint8_t *q = out + 8;
	for (unsigned i = 0; i < s.count; ++i) {
		const Gap &g = s.trace[(s.head + 7u - i) % 8u];
		q = put32(q, g.start);
		q = put16(q, g.duration);
		*q++ = g.channel;
		*q++ = g.rssi;
		*q++ = g.misses;
		*q++ = g.repeats;
	}
	q = out + LS_TRACE_V1_LEN;
	// Preserve the A/B/C and recovery offsets for Link2 readers.
	for (unsigned i = 0; i < 3; ++i)
		q = put32(q, s.cycles[i]);
	q = put32(q, s.recoveries);
	q = put32(q, s.cycles[POLL_ASYNC]);
	q = put32(q, s.slips);
	q = put32(q, s.slipMax);
	q = put32(q, s.queued);
	q = put32(q, s.queued ? s.ages / s.queued : 0);
	q = put32(q, s.ageMax);
	q = put32(q, s.overflow);
	q = put32(q, s.faults);
	q = put32(q, s.attempts);
	q = put32(q, s.timeouts);
	q = put32(q, s.crc);
	q = put32(q, s.retries);
	q = put32(q, s.saves);
	q = put32(q, s.episodes);
	q = put32(q, s.signalN);
	q = put32(q, s.signalN ? s.signalSum * 10 / s.signalN : 0);
	*q++ = s.strongest;
	*q++ = s.weakest;
	q = put32(q, s.changes);
	for (const auto &b : s.bands) {
		*q++ = b.channel;
		q = put32(q, b.polls);
		q = put32(q, b.fresh);
	}
}

static uint8_t *putGaps(uint8_t *q, const LsSlot &s)
{
	q = put16(q, s.gapsLong);
	q = put16(q, s.gapsLate);
	q = put16(q, s.gapsStale);
	return put16(q, s.gapsHop);
}

void linkStatsSnapshot(uint8_t *out, uint8_t slot, uint8_t channel,
		       bool adaptive)
{
	const LsSlot &s = s_slot[slot];
	uint8_t *q = out;
	*q++ = 1;
	*q++ = slot;
	*q++ = channel;
	*q++ = adaptive;
	q = put32(q, s.totConnSec + (s.secConn ? 1u : 0u));
	q = put16(q, sat16(s.totStut + s.secStut));
	q = put16(q, sat16(s.totFrz + s.secFrz));
	q = put16(q, s.totWorst > s.secWorst ? s.totWorst : s.secWorst);
	putGaps(q, s);
}

size_t linkStatsBuildFrame(uint8_t *out, size_t cap, uint32_t now,
			   const LinkStatsPolicy &pol)
{
	if (cap < LS_FRAME_LEN)
		return 0;
	uint8_t *q = out;
	*q++ = 1; // version
	*q++ = pol.channel;
	*q++ = pol.flags;
	*q++ = pol.futile;
	*q++ = pol.recentHitches;
	q = put32(q, (now - s_resetMs) / 1000u);
	for (int k = 0; k < NSLOT; k++) {
		const LsSlot &s = s_slot[k];
		uint32_t polls = 0, replies = 0, st = 0, fz = 0;
		uint16_t worst = 0;
		uint8_t conn = 0;
		for (unsigned i = 0; i < LS_WINDOW_S; i++) {
			polls += s.rPolls[i];
			replies += s.rReplies[i];
			st += s.rStut[i];
			fz += s.rFrz[i];
			conn += s.rConn[i];
			if (s.rWorst[i] > worst)
				worst = s.rWorst[i];
		}
		const bool up = g_slot[k].used && g_connReplyMs[k] &&
				now - g_connReplyMs[k] < 300u;
		*q++ = (uint8_t)((g_slot[k].used ? 1 : 0) | (up ? 2 : 0) |
				 (s.lastEngine << 2));
		*q++ = g_linkRssi[k];
		*q++ = conn;
		q = put16(q, sat16(st));
		q = put16(q, sat16(fz));
		q = put16(q, worst);
		q = put16(q, polls ? (uint16_t)((replies * 1000u) / polls) :
				     0xFFFFu);
		q = put32(q, s.totStut + s.secStut);
		q = put32(q, s.totFrz + s.secFrz);
		q = put32(q, s.totConnSec);
		q = put16(q, s.totWorst > s.secWorst ? s.totWorst : s.secWorst);
	}
	*q++ = s_logN;
	// newest first
	for (unsigned i = 0; i < LS_LOG_MAX; i++) {
		if (i < s_logN) {
			const LsMove &m =
				s_log[(s_logHead + LS_LOG_MAX - 1 - i) %
				      LS_LOG_MAX];
			q = put16(q, sat16((now - m.ms) / 1000u));
			*q++ = m.from;
			*q++ = m.to;
			*q++ = (uint8_t)(m.cause | (m.ok ? 0x80 : 0));
			q = put16(q, m.before);
			*q++ = m.beforeConn;
			q = put16(q, m.after);
			*q++ = m.afterConn;
		} else {
			memset(q, 0, 11);
			q += 11;
		}
	}
	// Preserve the v1 prefix for older configurators.
	for (int k = 0; k < NSLOT; k++)
		q = putGaps(q, s_slot[k]);
	memcpy(q, g_lastSession, LS_SNAPSHOT_LEN);
	q += LS_SNAPSHOT_LEN;
	*q++ = pol.engine;
	return (size_t)(q - out);
}
