// Switch Pro poll timing. All deadlines are in the same 1 MHz timer domain.
#pragma once
#include <stdint.h>

enum PollMode : uint8_t { POLL_CONTROL, POLL_TURN, POLL_TIMED, POLL_ASYNC };

inline PollMode pollMode(uint8_t value)
{
	return value <= POLL_ASYNC ? (PollMode)value : POLL_CONTROL;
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

struct PollHealth {
	bool used = false, confirmed = false, fallback = false;
	uint8_t missed = 0;
	static const uint8_t none = 0xff;
	uint8_t recovering = none;
	uint8_t needFresh = 0, fades = 0;
	uint32_t firstFadeMs = 0;

	bool available() const
	{
		return !fallback && recovering == none;
	}

	// Count E3 cycles after retries. A relay can independently
	// return input and must not validate a broken E3 turnaround.
	bool finish(uint8_t slot, bool replied, bool async = false,
		    uint32_t nowMs = 0)
	{
		if (!available())
			return false;
		used = true;
		if (replied) {
			confirmed = true;
			missed = 0;
			return false;
		}
		if (++missed < 8)
			return false;
		missed = 0;
		if (!confirmed) {
			fallback = true;
			return false;
		}
		// An intermittently failing engine can alternate one good
		// reply with a run of misses. Bound that loop in Link3.
		if (async) {
			if (!fades || nowMs - firstFadeMs >= 1000u) {
				firstFadeMs = nowMs;
				fades = 0;
			}
			if (++fades >= 3) {
				fallback = true;
				return false;
			}
		}
		needFresh = async ? 3 : 1;
		recovering = slot;
		return true;
	}

	void control(uint8_t slot, bool fresh)
	{
		if (slot == none || slot != recovering)
			return;
		if (!fresh) {
			needFresh = fades ? 3 : 1;
			return;
		}
		if (--needFresh == 0) {
			// A proves the controller is back. The resumed E3 path
			// must earn its own retry or a failed engine loops forever.
			confirmed = false;
			recovering = none;
		}
	}

	uint8_t status(PollMode requested) const
	{
		return requested | (used ? 4u : 0u) | (fallback ? 8u : 0u) |
		       (recovering != none ? 16u : 0u) |
		       (confirmed ? 32u : 0u) | 64u;
	}
};
