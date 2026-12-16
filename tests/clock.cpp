#include <cassert>
#include <cstdint>
#include <cstdio>

static struct {
	uint32_t CYCCNT;
} counter;
static auto *const DWT = &counter;
static unsigned enables;
static uint32_t wallMs;
static bool dwt_enabled()
{
	return enables != 0;
}
static void dwt_enable()
{
	++enables;
	counter.CYCCNT = 0;
}
static uint32_t millis()
{
	return wallMs;
}
#include "firmware_clock.h"
#include "poll_plan.h"

int main()
{
	firmwareClockBegin();
	DWT->CYCCNT = 321;
	firmwareClockBegin();
	assert(enables == 1 && firmwareMicros() == 5);
	uint64_t cycles = 321;
	uint32_t prev = 5;
	// Include the first raw cycle wrap and several complete 32-bit
	// SInput timestamp wraps. Vary phase to exercise fractional carry.
	for (unsigned n = 0; n < 2500000; n++) {
		uint32_t step = 256000 + n % 63;
		cycles += step;
		DWT->CYCCNT += step;
		uint32_t us = firmwareMicros();
		assert(us == uint32_t(cycles / 64));
		assert(us - prev == 4000 || us - prev == 4001);
		prev = us;
	}
	// Replay the diagnostic measurement at its actual 1 s cadence.
	for (unsigned i = 0; i < 300; i++) {
		DWT->CYCCNT += 64000000;
		uint32_t us = firmwareMicros();
		assert(us - prev == 1000000);
		prev = us;
	}
	wallMs = 0xffffffffu;
	for (int i = 0; i < 512; i++)
		assert(firmwareMicros() == prev);
	wallMs += 3;
	assert(firmwareMicros() - prev == 3000);
	DWT->CYCCNT += 64000;
	assert(firmwareMicros() - prev == 4000);
	assert(pollMode(0xff) == POLL_ASYNC && pollMode(0) == POLL_CONTROL);
	assert(pollMode(1) == POLL_ASYNC && pollMode(2) == POLL_ASYNC);
	assert(pollMode(3) == POLL_ASYNC && pollMode(4) == POLL_CONTROL);
	puts("Shared clock startup, raw and timestamp wraps, diagnostic cadence, stopped counter and polling defaults passed");
}
