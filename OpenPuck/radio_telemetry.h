#pragma once
#include <stdint.h>
#include <string.h>

namespace transport
{
constexpr unsigned recordSize = 240;
constexpr uint16_t unknown = 65535;
inline uint16_t msOffset(uint32_t delta)
{
	return delta / 1000 >= unknown ? unknown - 1 : delta / 1000;
}
struct Gap {
	uint32_t start = 0;
	uint16_t miss = unknown, bad = unknown, valid = unknown,
		 fresh = unknown, usb = unknown, stable = unknown, attempts = 0,
		 longest = 0;
	uint8_t channel = 0, flags = 0;
};
struct RetrySample {
	uint16_t attempts = 0, valid = 0, fresh = 0;
	void record(bool ok, bool updated)
	{
		if (attempts == 65535)
			return;
		++attempts;
		valid += ok || updated;
		fresh += updated;
	}
};
struct Migration {
	uint16_t combined = 0;
	uint32_t hunts = 0, probes = 0, foundOld = 0, foundNew = 0, expired = 0;
	uint32_t backup = 0, burst = 0, commands = 0;
	uint16_t ack = 0, verified = 0, reversed = 0, restored = 0, aborted = 0;
};
// No per-packet allocation, division or storage I/O. Pair each
// completed RSSI measurement with its own CRC outcome.
struct Evidence {
	uint32_t received[3] = {}, bad[3] = {}, started = 0;
	uint16_t resets = 0, finished[2] = {}, delayed[2] = {};
	uint8_t mode = 1;
	bool pending = false, arm = false;
	void sample(uint8_t db, bool crc)
	{
		if (!db || db >= 127)
			return;
		unsigned bin = db <= 64 ? 0 : db <= 74 ? 1 : 2;
		if (received[bin] < 0xffffff) {
			++received[bin];
			bad[bin] += crc;
		}
	}
	// A comparison unit runs from the first eligible bad home reply
	// through the next fresh report. Never flip arms inside a fade.
	bool observe(uint8_t setting, uint32_t now, bool homeBad, bool fresh,
		     bool searching)
	{
		if (mode != setting) {
			mode = setting;
			pending = false;
			resets = 0;
			finished[0] = finished[1] = delayed[0] = delayed[1] = 0;
		}
		if (fresh && pending) {
			if (finished[arm] < 65535) {
				++finished[arm];
				delayed[arm] += now - started >= 100;
			}
			pending = false;
		}
		if (!homeBad || fresh)
			return false;
		if (!pending) {
			pending = true;
			started = now;
			arm = mode == 2 ? finished[1] <= finished[0] :
					  mode == 1;
		}
		if (arm && searching && resets < 16383)
			++resets;
		return arm;
	}
};
struct Timeline {
	Evidence evidence;
	Migration moves;
	bool versionSent = false, relayPending = false;
	uint8_t requests = 0;
	bool versionOne = false;
	uint32_t relayUs = 0;
	uint16_t empty = 0, emptyBackup = 0, emptyAfterRelay = 0,
		 emptyDuringGap = 0;
	void relay(uint32_t us)
	{
		relayPending = true;
		relayUs = us;
	}
	void pollContact(uint32_t us, bool bareAck, bool backup)
	{
		if (bareAck) {
			if (empty < 65535)
				++empty;
			if (backup && emptyBackup < 65535)
				++emptyBackup;
			if (relayPending && us - relayUs <= 8000 &&
			    emptyAfterRelay < 65535)
				++emptyAfterRelay;
			if (seen && us - last >= 10000 && us - last < 500000 &&
			    emptyDuringGap < 65535)
				++emptyDuringGap;
		}
		relayPending = false;
	}
	void announced()
	{
		movingTo = 0;
		versionOne = false;
		versionSent = true;
		if (requests < 255)
			++requests;
	}
	uint32_t targeted = 0, deferredMoves = 0, returns = 0;
	uint16_t earliest = unknown, longestReturn = 0, versions[3] = {};
	void discovery(uint32_t age, bool moving)
	{
		movingTo = 0;
		versionOne = false;
		++targeted;
		deferredMoves += moving;
		if (age < earliest)
			earliest = age;
	}
	uint8_t protocol(const uint8_t *payload, uint8_t len)
	{
		const unsigned v = len >= 2 && payload[1] <= 1 ? payload[1] : 2;
		versionOne = versionSent && v == 1;
		if (!versionOne)
			movingTo = 0;
		if (versions[v] < 65535)
			++versions[v];
		return v == 2 ? 255 : v;
	}
	RetrySample sample[3];
	uint16_t maps = 0, confirmed = 0;
	uint8_t home = 0, tries = 0;
	bool ready = false;
	uint8_t movingTo = 0;
	uint32_t sent = 0;
	void connected(uint8_t ch, bool returning)
	{
		if (returning)
			versionSent = versionOne = false;
		if (home != ch || returning) {
			if (returning || movingTo != ch)
				movingTo = 0;
			home = ch;
			tries = 0;
			ready = false;
		}
	}
	// The scored E4 carries the same three entries as initial setup.
	// Suspend backup searches until a later report verifies the target.
	void beginMapMove(uint8_t from, uint8_t to)
	{
		movingTo = home == from && ready && versionSent && versionOne ?
				   to :
				   0;
		if (ready)
			tries = 0;
		ready = false;
	}
	void finishMapMove(uint8_t to, bool verified, uint32_t elapsed)
	{
		// The trigger can already be 50 ms old. Stay inside the 300 ms
		// live window. Setup counters only count actual setup exchanges.
		ready = verified && elapsed < 250 && movingTo &&
			movingTo == to && home == to && versionSent &&
			versionOne;
		movingTo = 0;
	}
	bool due(uint32_t now) const
	{
		return home >= 4 && home < 80 && !ready && tries < 3 &&
		       (!tries || now - sent >= 40);
	}
	void started(uint32_t now)
	{
		sent = now;
		++tries;
		if (maps < 65535)
			++maps;
	}
	void response(bool match)
	{
		if (match && !ready) {
			ready = true;
			if (confirmed < 65535)
				++confirmed;
		}
	}
	struct Follow {
		uint16_t late = 0, rescued = 0, next = 0, fresh = 0;
	};
	Follow follow[3];
	uint8_t pending = 0, pendingHome = 0;
	uint32_t lastRxUs = 0, retryUs = 0;
	void primary(uint8_t ch, uint32_t launch, bool fresh)
	{
		if (pending && pendingHome == ch && launch - retryUs <= 8000u) {
			auto &row = follow[pending - 1];
			if (row.next < 65535) {
				++row.next;
				row.fresh += fresh;
			}
		}
		pending = 0;
	}
	void retryResult(uint8_t arm, uint8_t ch, uint32_t launch, bool ok,
			 bool fresh)
	{
		sample[arm - 1].record(ok, fresh);
		auto &row = follow[arm - 1];
		if (launch - lastRxUs >= 49000u && row.late < 65535) {
			++row.late;
			row.rescued += fresh;
		}
		if (fresh) {
			pending = arm;
			pendingHome = ch;
			retryUs = launch;
		}
	}
	Gap current, history[8];
	uint32_t last = 0, wall = 0, previous = 0, count = 0, longLoss = 0;
	uint32_t ages[65] = {}, samples = 0;
	uint8_t steady = 0, observed = 0;
	void observe(uint8_t ch)
	{
		if (!observed)
			observed = ch;
		else if (observed != ch)
			observed = 255;
	}
	uint32_t lastGapUs = 0;
	bool usbPending = false;
	bool seen = false, probing = false;
	void attempt(uint32_t launch, uint32_t end, uint32_t now, uint8_t ch,
		     bool timeout, bool corrupt, bool valid, bool fresh,
		     bool retry, bool handoff)
	{
		if (seen && now - wall < 3000u) {
			auto &g = current;
			if (probing) {
				const auto spacing = launch - previous;
				if (spacing > g.longest)
					g.longest = spacing >= 65535 ? 65535 :
								       spacing;
			}
			previous = launch;
			probing = true;
			if (!g.attempts)
				g.channel = ch;
			++g.attempts;
			if (retry)
				g.flags |= 1;
			if (handoff)
				g.flags |= 2;
			if (timeout && g.miss == unknown)
				g.miss = msOffset(end - last);
			if (corrupt && g.bad == unknown)
				g.bad = msOffset(end - last);
			if (valid && g.valid == unknown)
				g.valid = msOffset(end - last);
		}
		if (!fresh)
			return;
		if (seen) {
			uint32_t elapsed = end - last;
			if (now - wall >= 3000u || elapsed >= 2500000u) {
				++longLoss;
				usbPending = false;
				steady = 0;
			} else if (elapsed >= 100000u) {
				if (elapsed >= 500000u) {
					++returns;
					if (msOffset(elapsed) > longestReturn)
						longestReturn =
							msOffset(elapsed);
				}
				current.fresh = msOffset(elapsed);
				current.start = wall;
				lastGapUs = last;
				usbPending = true;
				history[count++ % 8] = current;
				steady = 1;
			} else if (steady) {
				if (elapsed > 12000u)
					steady = 1;
				else if (++steady >= 5) {
					auto &g = history[(count - 1) % 8];
					g.stable = msOffset(end - lastGapUs);
					steady = 0;
				}
			}
		}
		seen = true;
		last = end;
		wall = now;
		current = Gap();
	}
	void queued(uint32_t age, uint32_t queueUs)
	{
		if (!seen)
			return;
		++samples;
		++ages[age < 16000u ? age / 250u : 64u];
		if (count && usbPending) {
			auto &g = history[(count - 1) % 8];
			g.usb = msOffset(queueUs - lastGapUs);
			usbPending = false;
		}
	}
	uint16_t quantile(unsigned permille) const
	{
		if (!samples)
			return 0;
		uint64_t n = 0;
		for (unsigned i = 0; i < 65; i++) {
			n += ages[i];
			if (n * 1000u >= (uint64_t)samples * permille)
				return i == 64 ? unknown : (i + 1) * 250;
		}
		return 0;
	}
};
struct Stats {
	Timeline slot[4];
	uint32_t irq = 0, watchdog = 0, beacons = 0, scans = 0, urgent = 0,
		 deferrals = 0;
	// Versioned TLVs. Timestamps in each gap are relative to last good input.
	void save(uint8_t *out, unsigned k, uint8_t flags, uint8_t fault,
		  uint8_t lock = 0, uint8_t channel = 0) const
	{
		memset(out, 0, recordSize);
		if (k >= 4)
			return;
		auto &s = slot[k];
		uint8_t *p = out;
		auto u16 = [&](uint16_t x) {
			*p++ = x;
			*p++ = x >> 8;
		};
		auto u32 = [&](uint32_t x) {
			u16(x);
			u16(x >> 16);
		};
		*p++ = 1;
		*p++ = 1;
		*p++ = 42;
		*p++ = flags;
		*p++ = fault;
		u32(s.count);
		u32(s.longLoss);
		u32(irq);
		u32(watchdog);
		u32(beacons);
		u32(scans);
		u32(urgent);
		u32(deferrals);
		u16(s.quantile(500));
		u16(s.quantile(990));
		u16(s.quantile(999));
		u16(s.samples > 65535 ? 65535 : s.samples);
		// Keep three detailed freezes plus retry and migration evidence.
		static_assert(45 + 3 * 24 + 24 + 48 + 24 + 24 + 3 <= recordSize,
			      "retry samples");
		*p++ = 5;
		*p++ = 46;
		for (auto &row : s.sample) {
			u16(row.attempts);
			u16(row.valid);
			u16(row.fresh);
		}
		u16(s.maps);
		u16(s.confirmed);
		for (auto &row : s.follow) {
			u16(row.late);
			u16(row.rescued);
			u16(row.next);
			u16(row.fresh);
		}
		// Tag 10 replaces tags 6 and 7 within their 48-byte budget.
		*p++ = 10;
		*p++ = 46;
		auto &m = s.moves;
		auto small = [&](uint32_t n) { *p++ = n >= 255 ? 255 : n; };
		auto wide = [&](uint32_t n) { u16(n >= 65535 ? 65535 : n); };
		auto medium = [&](uint32_t n) {
			u16(n);
			*p++ = n >> 16;
		};
		small(m.backup);
		wide(m.burst);
		wide(m.commands);
		small(m.ack);
		small(m.verified);
		small(m.reversed);
		small(m.restored);
		small(m.aborted);
		small(m.hunts);
		wide(m.probes);
		small(m.foundOld);
		small(m.foundNew);
		small(m.expired);
		wide(m.combined);
		auto &ev = s.evidence;
		for (unsigned i = 0; i < 3; i++) {
			medium(ev.received[i]);
			medium(ev.bad[i]);
		}
		u16((ev.resets << 2) | ev.mode);
		for (unsigned i = 0; i < 2; i++) {
			u16(ev.finished[i]);
			u16(ev.delayed[i]);
		}
		// Keep the same record size and three full traces. The panel
		// renders saturated counts as lower bounds.
		*p++ = 9;
		*p++ = 22;
		u16(s.targeted > 65535 ? 65535 : s.targeted);
		u16(s.deferredMoves > 65535 ? 65535 : s.deferredMoves);
		u16(s.returns > 65535 ? 65535 : s.returns);
		u16(s.earliest);
		u16(s.longestReturn);
		u16(s.empty);
		u16(s.emptyBackup);
		u16(s.emptyAfterRelay);
		u16(s.emptyDuringGap);
		*p++ = s.requests;
		for (auto v : s.versions)
			*p++ = v > 255 ? 255 : v;
		for (unsigned i = 0; i < 3 && i < s.count; i++) {
			const auto &g = s.history[(s.count - 1 - i) % 8];
			*p++ = 2;
			*p++ = 22;
			u32(g.start);
			u16(g.miss);
			u16(g.bad);
			u16(g.valid);
			u16(g.fresh);
			u16(g.usb);
			u16(g.stable);
			u16(g.attempts);
			u16(g.longest);
			*p++ = g.channel;
			*p++ = g.flags;
		}

		*p++ = 3;
		*p++ = 1;
		*p = lock |
		     ((lock && (s.observed != lock || channel != lock)) ? 0x80 :
									  0);
	}
};
inline Stats &stats()
{
	static Stats instance;
	return instance;
}
}
