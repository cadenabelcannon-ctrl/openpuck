// c++ -std=c++11 -IOpenPuck tests/link_stability.cpp OpenPuck/{link_stats,hitch_policy}.cpp -o /tmp/link-test && /tmp/link-test
#include "hitch_policy.h"
#include "link_stats.h"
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
	LinkStatsPolicy policy = { 52, LSP_ADAPTIVE, 0, 0 };
	uint8_t frame[LS_FRAME_LEN] = {};
	static_assert(LS_FRAME_LEN == 252, "panel wire layout");
	assert(!linkStatsBuildFrame(frame, sizeof frame - 1, 4000, policy));
	assert(linkStatsBuildFrame(frame, sizeof frame, 4000, policy) ==
	       sizeof frame);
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

int main()
{
	testCounters();
	const uint64_t only52 = 1ULL << ((52 - HP_CH_MIN) / 2);
	assert(simulate(-60, only52, false) == 52);
	assert(!simulate(-60, 0, false));
	assert(!simulate(-60, only52, true));
	assert(!simulate(-86, only52, false));
	puts("Link tests passed");
}
