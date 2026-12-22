#pragma once
#include "config.h"

// Only these endpoints emit a timed HID stream. The push controllers
// consume the decoded report in onReport45, including native Steam data.
inline bool streamMode(uint8_t mode)
{
	switch (mode) {
	case MODE_SW_HORI:
	case MODE_SW_PRO:
	case MODE_PS5:
	case MODE_HIDGYRO:
	case MODE_PS5_GAME:
	case MODE_DS4_GAME:
	case MODE_PS3:
	case MODE_DINPUT:
	case MODE_SINPUT:
		return true;
	default:
		return false;
	}
}

// The cadence belongs to a USB interface. Pending input and timings
// belong to its paired controller, which can occupy a different slot.
void streamReset();
void streamClear(uint8_t bond);
void streamCapture(uint8_t bond, uint32_t receivedUs);
bool streamDue(uint8_t port);
uint32_t streamButtons(uint8_t bond);
void streamQueued(uint8_t bond);
