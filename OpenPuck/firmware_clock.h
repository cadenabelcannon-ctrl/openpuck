#pragma once
#include <Arduino.h>

// Enabling DWT resets its counter and changes how the core implements
// micros(). Select it once before any application timers are sampled.
inline void firmwareClockBegin()
{
	if (!dwt_enabled())
		dwt_enable();
}

// Main task only. Sample at least once per 2^32 cycles (67.1 seconds).
// Subtract before dividing so wrap is unsigned and partial us carry
// forward. The wire timestamp still wraps naturally at 2^32 us.
inline uint32_t firmwareMicros()
{
	static uint32_t prev = 0, us = 0;
	static uint32_t stalled = 0, wall = 0;
	const uint32_t elapsed = (DWT->CYCCNT - prev) >> 6;
	if (elapsed) {
		prev += elapsed << 6;
		us += elapsed;
		stalled = 0;
	} else if (stalled < 512u) {
		// Even a stopped DWT must eventually release a blocking radio wait.
		if (++stalled == 512u)
			wall = millis();
	} else {
		const uint32_t now = millis();
		us += (now - wall) * 1000u;
		wall = now;
	}
	return us;
}
