#pragma once
#include <stdint.h>

namespace adaptive
{
// The controller can hear a request whose reply we miss. A rotation driven
// by actual attempts needs no estimate of the controller's receive phase.
struct Search {
	uint32_t first = 0;
	uint8_t home = 0, next = 0;
	bool missing = false, expired = false;
	void clear()
	{
		missing = expired = false;
		next = 0;
	}
	void observed(uint8_t primary, uint32_t launch, bool reply)
	{
		if (reply || home != primary)
			clear();
		home = primary;
		if (!reply && !missing) {
			first = launch;
			missing = true;
		}
	}
	uint8_t choose(uint8_t primary, uint32_t launch, bool eligible)
	{
		if (!eligible || !missing || expired || primary != home)
			return 0;
		uint32_t age = launch - first;
		// ceil(328 ticks at 32768 Hz). Keep the ceiling of the 16384-tick
		// transaction even if the controller never returns.
		if (age >= 500000u) {
			expired = true;
			return 0;
		}
		if (age < 10010u)
			return 0;
		const uint8_t arm[] = { 2, 3, 1 };
		auto a = arm[next];
		next = (next + 1) % 3;
		return a;
	}
};

// A reverse command can arrive even when the ACK is lost. A response on
// 2 or 80 cannot distinguish the maps. Only fresh primary input can.
struct Reconcile {
	uint8_t slot = 0, oldCh = 0, newCh = 0, found = 0, cursor = 0;
	bool active() const
	{
		return oldCh != 0;
	}
	void begin(uint8_t s, uint8_t from, uint8_t to)
	{
		slot = s;
		oldCh = from;
		newCh = to;
		found = cursor = 0;
	}
	void cancel()
	{
		oldCh = found = 0;
	}
	bool matches(uint8_t s, uint8_t home) const
	{
		return active() && s == slot && home == oldCh;
	}
	uint8_t retry()
	{
		const uint8_t list[] = { newCh, 2, newCh, 80 };
		return list[cursor++ & 3];
	}
	void observe(uint8_t s, uint8_t physical, bool fresh)
	{
		if (active() && s == slot && fresh &&
		    (physical == oldCh || physical == newCh))
			found = physical;
	}
};
}
