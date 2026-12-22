// Exercise the firmware stream handoff against deterministic USB and RF clocks.
#include <cassert>
#include <cstdio>
#include <cstdint>
#include "stream_output.h"
#include "triton.h"

static uint32_t us, ms, queued[NSLOT], lastAge[NSLOT], samplesQueued[NSLOT];
static unsigned overflow[NSLOT], mapped;
static bool scheduled;
uint8_t g_usbMode;
PuckInput g_in[NSLOT];
static uint32_t millis()
{
	return ms;
}
bool pollAsyncSelected()
{
	return scheduled;
}
uint32_t pollAsyncClock()
{
	return us;
}
uint32_t switchProButtons(uint8_t bond)
{
	assert(g_usbMode == MODE_SW_PRO);
	++mapped;
	return g_in[bond].buttons << 1;
}
void link3Overflow(uint8_t slot)
{
	++overflow[slot];
}
void linkStatsUsbQueued(uint8_t slot, uint32_t t)
{
	assert(t == ms);
	++queued[slot];
}
void link3Queued(uint8_t slot, uint32_t age)
{
	lastAge[slot] = age;
	++samplesQueued[slot];
}
#include "../OpenPuck/stream_output.cpp"

int main()
{
	static_assert(MODE_MAX == 12, "classify new USB mode in replay");
	unsigned streams = 0;
	for (int mode = 0; mode <= MODE_MAX; ++mode) {
		g_usbMode = mode;
		streamReset();
		scheduled = true;
		mapped = 0;
		const bool push = mode == MODE_XBOX || mode == MODE_XBOX_OG ||
				  mode == MODE_STEAM || mode == MODE_LIZARD;
		assert(streamMode(mode) != push);
		if (push) {
			unsigned prior = overflow[0];
			for (int i = 0; i < 10; ++i) {
				g_in[0].buttons = i;
				streamCapture(0, i);
			}
			assert(overflow[0] == prior && !mapped &&
			       !samples[0].pending);
			continue;
		}
		++streams;
		const unsigned key = mode == MODE_SW_PRO ? 2 : 1;
		// Two fresh reports in one radio frame share a timestamp.
		us = 0;
		g_in[2].buttons = 1;
		streamCapture(2, 0);
		g_in[2].buttons = 0;
		streamCapture(2, 0);
		assert(streamButtons(2) == key);
		us += 4000;
		assert(streamButtons(2) == 0);
		streamReset();
		// USB port zero owns controller 3. Another endpoint is independent.
		us = 0xffffff00u;
		ms = 0xfffffffeu;
		assert(streamDue(0) && !streamDue(0) && streamDue(1));
		g_in[2].buttons = 1;
		streamCapture(2, us + 10u);
		g_in[2].buttons = 0;
		streamCapture(2, us + 2500u);
		g_in[1].buttons = 4;
		streamCapture(1, us + 3600u);
		us += 3999;
		assert(!streamDue(0));
		++us;
		ms += 4;
		assert(streamDue(0) && streamButtons(2) == key);
		unsigned before = samplesQueued[2];
		streamQueued(2);
		assert(lastAge[2] == 1500 && samplesQueued[2] == before + 1);
		assert(streamButtons(1) == key * 4);
		us += 4000;
		assert(streamDue(0) && streamButtons(2) == 0);
		streamQueued(2);
		assert(samplesQueued[2] == before + 1);
		// A host stall drops old edges. A link drop clears pending data.
		g_in[2].buttons = 1;
		streamCapture(2, us);
		g_in[2].buttons = 0;
		streamCapture(2, us + 2);
		us += 20001;
		assert(streamButtons(2) == 0 && streamDue(0) && !streamDue(0));
		g_in[2].buttons = 1;
		streamCapture(2, us);
		g_in[2].buttons = 0;
		streamClear(2);
		assert(!streamButtons(2) && !samples[2].pending);
		before = overflow[2];
		for (unsigned i = 1; i <= 5; ++i) {
			g_in[2].buttons = i;
			streamCapture(2, us + i);
		}
		us += 6;
		assert(overflow[2] == before + 1 &&
		       streamButtons(2) == 5 * key);
		// Manual A or rescue never consumes an old D button state.
		g_in[2].buttons = 1;
		streamCapture(2, us);
		scheduled = false;
		g_in[2].buttons = 0;
		assert(!streamDue(0));
		ms += 4;
		assert(streamDue(0) && streamButtons(2) == 0);
		assert(!samples[2].pending &&
		       ((mode == MODE_SW_PRO) == !!mapped));
	}
	assert(streams == 9 && !streamMode(255));
	streamCapture(255, 1);
	streamClear(255);
	streamQueued(255);
	assert(!streamDue(255) && !streamButtons(255));
	puts("All 13 modes: push isolation, timed HID taps, queue age, remapping, expiry and fallback passed");
}
