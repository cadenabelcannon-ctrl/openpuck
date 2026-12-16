// Switch Pro poll timing. All deadlines are in the same 1 MHz timer domain.
#pragma once
#include <stdint.h>

enum PollMode : uint8_t { POLL_CONTROL = 0, POLL_ASYNC = 3 };

inline PollMode pollMode(uint8_t value)
{
	// Switch Pro defaults to D on erased storage (0xff). Retired B/C
	// preferences migrate to D. Preserve explicit A and reject other values.
	return (value == 255 || (value >= 1 && value <= POLL_ASYNC)) ?
		       POLL_ASYNC :
		       POLL_CONTROL;
}

inline uint8_t pollS1(uint8_t pid)
{
	return ((pid & 3u) << 1) | 1u;
}

// A handoff consumes a PID without sending a relay. Independent counters
// can then alias even if both were initialized two IDs apart.
inline uint8_t relayS1(uint8_t pid)
{
	return pollS1(pid + 2u);
}

struct PollPlan {
	static const uint32_t period = 4000, lead = 300, guard = 24,
			      asyncLead = 2200;
	uint32_t next = 0;
	bool valid = false;

	bool ready(uint32_t now, uint32_t advance = lead) const
	{
		return !valid || (int32_t)(next - now) <= (int32_t)advance;
	}

	uint32_t schedule(uint32_t now, uint32_t advance = lead)
	{
		// A late loop starts a new period. Never emit a catch-up
		// burst or arm a compare in the past (71 minutes to wrap).
		const int32_t delta = (int32_t)(next - now);
		uint32_t start = valid && delta >= (int32_t)guard &&
						 delta <= (int32_t)advance ?
					 next :
					 now + guard;
		next = start + period;
		valid = true;
		return start;
	}

	bool room(uint32_t now, uint32_t budget) const
	{
		const int32_t left = (int32_t)(next - now);
		return valid && left > (int32_t)budget &&
		       left <= (int32_t)period;
	}
};
