// c++ -std=c++11 -IOpenPuck tests/link_stability.cpp OpenPuck/{link_stats,hitch_policy}.cpp -o /tmp/link-test && /tmp/link-test
#include "hitch_policy.h"
#include "link_stats.h"
#include "poll_plan.h"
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

static uint8_t simulate(int signal, uint64_t allowed, bool stale)
{
	HitchPolicy h;
	h.begin(18, 0);
	h.setBackstop(false);
	linkStatsReset(0);
	for (uint32_t t = 4; t <= 10000; t += 4) {
		const bool gap = t < 8000 && t >= 2000 && t % 2000 < 100;
		const bool replied = !gap || stale;
		const uint32_t done = t + (t % 2000 == 100);
		const bool loss = linkStatsPoll(0, replied, !gap, done);
		h.notePoll(replied, signal, loss);
		if (t % 100 == 0) {
			const uint8_t target = h.tick(done, true, allowed);
			if (t == 10000) {
				assert(h.recentHitches() == (stale ? 0u : 3u));
				return target;
			}
			assert(!target);
		}
	}
	return 0;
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
	assert(trace[0] == 2 && trace[1] == 1 && trace[6] == 1);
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
	assert(pollMode(255) == POLL_CONTROL && pollMode(3) == POLL_CONTROL);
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

static void testRecovery(PollMode mode)
{
	PollHealth startup;
	for (int i = 0; i < 8; ++i)
		assert(!startup.finish(1, false));
	assert(startup.fallback && !startup.available());
	startup.control(1, true);
	assert(!startup.available() && (startup.status(mode) & 8));

	PollHealth h;
	for (int i = 0; i < 7; ++i)
		assert(!h.finish(1, false));
	assert(h.available());
	assert(!h.finish(1, true));
	assert(h.missed == 0 && h.confirmed);
	for (int fade = 0; fade < 10; ++fade) {
		for (int i = 0; i < 7; ++i)
			assert(!h.finish(1, false));
		assert(h.available());
		assert(h.finish(1, false));
		assert(!h.available() && !h.fallback);
		assert((h.status(mode) & 24) == 16);
		for (int i = 0; i < 250; ++i)
			h.control(1, false);
		h.control(0, true);
		assert(!h.available());
		h.control(1, true);
		assert(h.available() && h.missed == 0 && !h.confirmed);
		assert((h.status(mode) & 24) == 0);
		for (int i = 0; i < 7; ++i)
			assert(!h.finish(1, false));
		assert(!h.finish(1, true));
		assert(h.confirmed && h.available());
	}
	h.fallback = true;
	h.control(1, true);
	assert(!h.finish(1, true) && !h.available());
}

static void testMidSessionFailure(PollMode mode)
{
	// B or C worked initially, then stopped returning E3 input.
	// A still delivers fresh input on every cycle.
	PollHealth h;
	assert(!h.finish(1, true));
	unsigned attempts = 0, recoveries = 0;
	for (unsigned cycle = 0; cycle < 250 * 60; ++cycle) {
		if (h.available()) {
			++attempts;
			if (h.finish(1, false))
				++recoveries;
		} else {
			h.control(1, true);
		}
	}
	assert(recoveries == 1 && attempts == 16);
	assert(!h.available() && h.fallback);
	assert((h.status(mode) & 56) == 8);
}

static void testExposure()
{
	uint8_t trace[LS_TRACE_LEN];
	static_assert(LS_TRACE_LEN == 104, "extended trace");
	linkStatsReset(0);
	linkStatsPoll(0, false, false, 4);
	linkStatsPoll(0, true, true, 8);
	linkStatsPoll(0, true, true, 12, 52, POLL_TURN);
	for (int n = 1; n <= 8; ++n)
		linkStatsPoll(0, false, false, 12 + 4 * n, 52, POLL_TIMED,
			      n == 8);
	for (int n = 1; n <= 300; ++n)
		linkStatsPoll(0, false, false, 44 + 4 * n);
	linkStatsPoll(0, true, true, 1248);
	linkStatsPoll(0, true, true, 1252, 52, POLL_TIMED);
	linkStatsTrace(trace, 0);
	assert(word(trace + 88) == 302 && word(trace + 92) == 1 &&
	       word(trace + 96) == 9);
	assert(word(trace + 100) == 1);
	linkStatsTrace(trace, 1);
	assert(!word(trace + 88) && !word(trace + 100));
	linkStatsReset(1300);
	linkStatsTrace(trace, 0);
	assert(!word(trace + 88) && !word(trace + 100));
}

int main()
{
	testCounters();
	testTrace();
	testPolling();
	testRecovery(POLL_TURN);
	testRecovery(POLL_TIMED);
	testMidSessionFailure(POLL_TURN);
	testMidSessionFailure(POLL_TIMED);
	testExposure();
	const uint64_t only52 = 1ULL << ((52 - HP_CH_MIN) / 2);
	assert(simulate(-60, only52, false) == 52);
	assert(!simulate(-60, 0, false));
	assert(!simulate(-60, only52, true));
	assert(!simulate(-86, only52, false));
	puts("Link tests passed");
}
