#include "link_stats.h"
#include "poll_cycle.h"
#include "rf_link.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

Slot g_slot[NSLOT] = {};
unsigned long g_connReplyMs[NSLOT] = {};
volatile uint8_t g_linkRssi[NSLOT] = {};

static uint16_t word(const uint8_t *p)
{
	return p[0] | (p[1] << 8);
}

static void testCounters()
{
	linkStatsReset(0);
	assert(!linkStatsPoll(0, true, true, 4));
	for (uint32_t t = 8; t < 44; t += 4)
		linkStatsPoll(0, false, false, t);
	assert(linkStatsPoll(0, true, true, 44));
	for (uint32_t t = 48; t < 144; t += 4)
		linkStatsPoll(0, true, false, t);
	assert(!linkStatsPoll(0, true, true, 144));
	assert(!linkStatsPoll(0, true, true, 244));
	linkStatsHandoff(1);
	assert(!linkStatsPoll(0, true, true, 1444));
	assert(!linkStatsPoll(0, true, true, 3944));
	assert(!linkStatsPoll(1, true, true, 3944));
	linkStatsSnapshot(g_lastSession, 0, 52, true);
	const uint8_t *p = g_lastSession;
	assert(p[0] == 1 && !p[1] && p[2] == 52 && p[3] == 1);
	assert(word(p + 8) == 4 && word(p + 10) == 3 && word(p + 12) == 1200);
	for (int i = 14; i < 22; i += 2)
		assert(word(p + i) == 1);
	linkStatsTick(4000);
	LinkStatsPolicy policy = { 52, LSP_ADAPTIVE, 0, 0, 6 };
	uint8_t frame[LS_FRAME_LEN] = {};
	static_assert(LS_FRAME_LEN == 253, "panel wire layout");
	assert(!linkStatsBuildFrame(frame, sizeof frame - 1, 4000, policy));
	assert(linkStatsBuildFrame(frame, sizeof frame, 4000, policy) ==
	       sizeof frame);
	assert(frame[252] == 6);
	assert(word(frame + 12) == 4 && word(frame + 14) == 3);
	assert(word(frame + 37) == 0);
	assert(!memcmp(frame + 198, p + 14, 8));
	assert(!memcmp(frame + 230, p, 22));
	linkStatsReset(4100);
	assert(!linkStatsPoll(0, true, true, 4900));
	linkStatsBuildFrame(frame, sizeof frame, 5000, policy);
	assert(!word(frame + 20) && !word(frame + 198));
	assert(!memcmp(frame + 230, p, 22));

	linkStatsReset(0xfffffff0u);
	linkStatsPoll(0, true, true, 0xfffffff0u);
	linkStatsPoll(0, false, false, 0xfffffff8u);
	linkStatsPoll(0, false, false, 8);
	assert(linkStatsPoll(0, true, true, 24));
}

static void testTrace()
{
	uint8_t trace[LS_TRACE_LEN];
	linkStatsReset(0);
	linkStatsUsbQueued(0, 1);
	g_linkRssi[0] = 62;
	linkStatsPoll(0, true, true, 1000, 18);
	linkStatsUsbQueued(0, 1001);
	linkStatsUsbQueued(0, 1100);
	linkStatsUsbQueued(0, 1200);
	linkStatsPoll(0, false, false, 1004, 18);
	linkStatsPoll(0, true, false, 1008, 18);
	g_linkRssi[0] = 75;
	linkStatsPoll(0, true, true, 1100, 52);
	linkStatsTrace(trace, 0);
	assert(trace[0] == 4 && trace[1] == 1 && trace[6] == 1);
	assert(word(trace + 2) == 100 && word(trace + 4) == 1);
	assert(trace[8] == 1 && word(trace + 12) == 100);
	assert(trace[14] == 18 && trace[15] == 62);
	assert(trace[16] == 1 && trace[17] == 1);
	for (unsigned i = 1; i <= 10; ++i)
		linkStatsPoll(0, true, true, 1100 + 1000 * i, i);
	linkStatsPoll(0, true, true, 100000, 40);
	linkStatsTrace(trace, 0);
	assert(trace[1] == 8 && word(trace + 12) == 65535);
	assert(trace[14] == 10 && trace[84] == 3);
	linkStatsTrace(trace, 1);
	assert(!trace[1] && !trace[6]);
	linkStatsReset(100001);
	linkStatsTrace(trace, 0);
	assert(!trace[1] && !trace[6]);
}

static void testPolling()
{
	assert(pollMode(255) == POLL_ASYNC && pollMode(3) == POLL_ASYNC);
	for (unsigned i = 0; i < 256; ++i) {
		for (unsigned hops = 0; hops < 16; ++hops) {
			uint8_t pid = i + hops;
			assert((pollS1(pid) ^ relayS1(pid)) == 4);
			assert(pollS1(pid - 1) != relayS1(pid));
			assert(pollS1(pid + 1) != relayS1(pid));
		}
	}
	PollPlan p;
	uint32_t start = p.schedule(0xffffffe0u);
	assert(start == 0xfffffff8u);
	for (unsigned i = 0; i < 2200000; ++i) {
		assert(!p.ready(start + 3699) && p.ready(start + 3700));
		assert(p.room(start + 2099, 1900));
		assert(!p.room(start + 2100, 1900));
		assert(!p.room(start + 4001, 900));
		uint32_t tx = p.schedule(start + 3700 + i % 277);
		assert(tx - start == 4000);
		start = tx;
	}
	assert(p.schedule(start + 20000) == start + 20024);
}

static void testExposure()
{
	uint8_t trace[LS_TRACE_LEN];
	static_assert(LS_TRACE_LEN == 232, "extended trace");
	linkStatsReset(0);
	linkStatsPoll(0, false, false, 4);
	linkStatsPoll(0, true, true, 8);
	linkStatsPoll(0, true, true, 12, 52, POLL_ASYNC);
	for (int n = 1; n <= 8; ++n)
		linkStatsPoll(0, false, false, 12 + 4 * n, 52, POLL_ASYNC,
			      n == 8);
	for (int n = 1; n <= 300; ++n)
		linkStatsPoll(0, false, false, 44 + 4 * n);
	linkStatsPoll(0, true, true, 1248);
	linkStatsPoll(0, true, true, 1252, 52, POLL_ASYNC);
	linkStatsTrace(trace, 0);
	assert(word(trace + 88) == 302 && word(trace + 92) == 0 &&
	       word(trace + 96) == 0 && word(trace + 104) == 10);
	assert(word(trace + 100) == 1);
	linkStatsTrace(trace, 1);
	assert(!word(trace + 88) && !word(trace + 100));
	linkStatsReset(1300);
	linkStatsTrace(trace, 0);
	assert(!word(trace + 88) && !word(trace + 100));
}

static void testAsync()
{
	assert(pollMode(3) == POLL_ASYNC && pollMode(4) == POLL_CONTROL);
	PollCycle c;
	for (unsigned pid = 0; pid < 256; pid++) {
		c.begin(2, 18, pid, 55, 6);
		const uint8_t tag = c.tag();
		assert(!c.retry(true, true, true));
		assert(!c.retry(false, false, true));
		assert(!c.retry(false, true, false));
		assert(c.retry(false, true, true));
		assert(c.tag() == tag && !c.retry(false, true, true));
		c.stage = ExchangeStage::Relay;
		assert((c.tag() ^ tag) == 4 && !c.retry(false, true, true));
	}

	using W = ReplyWindow;
	for (uint32_t start = 0xfffff000; start; start += 1) {
		W w = { 0xfffffffd, start, start + 1316 };
		assert(w.inspect(start - 100, 0xfffffffd, false, false, true,
				 false) == W::Pending);
		assert(w.inspect(start + 100, 0xfffffffe, true, true, false,
				 false) == W::Pending);
		assert(w.inspect(start + 400, 0xffffffff, true, true, true,
				 true) == W::Reply);
		assert(w.inspect(start + 1315, 0, true, true, true, false) ==
		       W::Pending);
		assert(w.inspect(start + 1316, 0, true, true, true, false) ==
		       W::Timeout);
		assert(w.inspect(start + 1516, 0, true, false, true, false) ==
		       W::Fault);
		assert(w.inspect(start, 3, false, false, true, false) ==
		       W::Fault);
		assert(w.inspect(start + 6000, 4, true, true, true, true) ==
		       W::Reply);
	}

	Link3Pacer usb;
	PollPlan p;
	uint32_t tx = p.schedule(0xfffffff0u, PollPlan::asyncLead);
	unsigned served = 0;
	for (unsigned i = 0; i < 2300000u; i++) {
		const uint32_t now = tx + 1800u + i % 1900;
		assert(p.ready(now, PollPlan::asyncLead));
		assert(p.schedule(now, PollPlan::asyncLead) == tx + 4000u);
		// USB can run while the radio is receiving. It must not
		// reissue a stream report for each service call.
		served += usb.due(tx + 180u + i % 111);
		assert(!usb.due(tx + 1000));
		tx += 4000;
	}
	assert(served == 2300000u);
	assert(usb.due(tx + 120000) && !usb.due(tx + 120005));

	Link3Buttons q;
	assert(!q.push(7, 0xfffffff0));
	assert(!q.push(0, 2));
	assert(q.pop(0, 3) == 7 && q.pop(0, 4003) == 0);
	assert(!q.push(4, 4100));
	assert(q.pop(1, 24100) == 1);
	for (int n = 2; n <= 5; n++)
		assert(!q.push(n, 25000 + n));
	assert(q.push(6, 25006));
	assert(q.pop(6, 26000) == 6 && !q.count);

	PollSlots slots;
	assert(slots.pick(0, 0) == -1);
	for (uint8_t mask = 1; mask < 16; ++mask) {
		uint8_t visited = 0;
		for (int n = 0; n < 4; ++n) {
			int k = slots.pick(mask, 0);
			assert(k >= 0 && k < 4);
			visited |= 1u << k;
		}
		assert(visited == mask);
		for (int k = 0; k < 4; ++k)
			if (mask & (1u << k))
				assert(slots.pick(mask, 1u << k) == k);
	}
	PollRecovery d;
	for (int n = 0; n < 500; ++n)
		assert(!d.finish(n % 3, false));
	for (int n = 0; n < 1000; ++n) {
		int slot = n % 3;
		assert(!d.finish(slot, true));
		assert(!(d.status() & 24));
		for (int j = 0; j < 250; ++j)
			assert(d.finish(slot, false) == (j == 7));
		assert((d.searching & (1u << slot)) && d.ready(0));
	}
	uint32_t now = 0xfffffff0u;
	for (unsigned i = 0; i < 20; ++i) {
		d.fault(now);
		const uint32_t wait = i < 4 ? 32u << i : 512u;
		assert(!d.ready(now + wait - 1) && d.ready(now + wait));
		now += wait;
	}

	linkStatsReset(0);
	linkStatsPoll(1, true, true, 1, 18, POLL_ASYNC);
	LinkStatsPolicy r2 = { 18, LSP_INDEPENDENT_D, 0, 0, 0xe7 };
	uint8_t live[LS_FRAME_LEN];
	linkStatsBuildFrame(live, sizeof live, 1, r2);
	assert(live[2] == 32 && (live[34] >> 2) == 4 && !(live[9] >> 2));
	link3Launch(1, 27);
	link3Queued(1, 89);
	link3Queued(1, 111);
	link3Overflow(1);
	link3Fault(1);
	uint8_t t[LS_TRACE_LEN];
	linkStatsTrace(t, 1);
	assert(t[0] == 4 && word(t + 104) == 1 && word(t + 108) == 1 &&
	       word(t + 112) == 27);
	assert(word(t + 116) == 2 && word(t + 120) == 100 &&
	       word(t + 124) == 111);
	assert(word(t + 128) == 1 && word(t + 132) == 1);
}

static void testLink4()
{
	assert(PollCycle::focus(999) && !PollCycle::focus(1000));
	linkStatsReset(0);
	uint8_t t[LS_TRACE_LEN];
	link4Attempt(0, 80, true, false, false, false, 4);
	g_linkRssi[0] = 70;
	link4Attempt(0, 80, false, false, false, true, 8);
	linkStatsPoll(0, true, true, 8, 80, POLL_ASYNC);
	link4Attempt(0, 80, false, true, false, false, 12, 81);
	g_linkRssi[0] = 80;
	link4Attempt(0, 80, false, false, true, true, 14);
	linkStatsPoll(0, true, true, 14, 80, POLL_ASYNC);
	link4Attempt(0, 80, true, false, false, false, 18, 50);
	const auto &ev = transport::stats().slot[0].evidence;
	assert(ev.received[2] == 1 && ev.bad[2] == 1 && !ev.received[0]);
	for (uint32_t ms = 18; ms <= 2500; ms += 4) {
		bool fresh = ms == 118 || ms == 222 ||
			     (ms > 222 && ms <= 2302) || ms == 2498;
		linkStatsPoll(0, fresh, fresh, ms, 80, POLL_ASYNC);
	}
	link4Attempt(0, 52, false, false, false, true, 2504);
	linkStatsTrace(t, 0);
	assert(t[0] == 4 && word(t + 136) == 5 && word(t + 140) == 1 &&
	       word(t + 144) == 1);
	assert(word(t + 148) == 1 && word(t + 152) == 1 && word(t + 156) == 2);
	assert(word(t + 160) == 3 && word(t + 164) == 766 && t[168] == 70 &&
	       t[169] == 80);
	assert(t[170] == 1 && t[174] == 80 && t[175] == 3 && t[179] == 2 &&
	       t[183] == 52);
}
int main()
{
	linkStatsReset(0);
	auto &trace = transport::stats().slot[0];
	linkStatsPoll(0, false, false, 1, 80);
	assert(!trace.observed);
	linkStatsPoll(0, true, true, 5, 74);
	assert(trace.observed == 74);
	linkStatsPoll(0, false, false, 9, 80);
	linkStatsPoll(0, true, true, 13, 74);
	assert(trace.observed == 255);
	linkStatsReset(14);
	assert(!trace.observed);
	testLink4();
	testAsync();
	testCounters();
	testTrace();
	testPolling();
	testExposure();
	puts("Link tests passed");
}
