#pragma once
#include "channel_policy.h"
namespace transport
{
// The stock delivery windows provide evidence, never a second D handoff.
// A known good alternate can rescue sustained loss without a quiet scan.
struct Channels {
	uint32_t evidence = 0;
	uint8_t source = 0, target = 0;
	void offer(uint8_t from, uint8_t to, uint32_t now)
	{
		source = from;
		target = to;
		evidence = now;
	}
	uint8_t choose(spectrum::Control &policy, uint32_t now, uint16_t avoid,
		       uint16_t good, bool neutral)
	{
		const uint8_t measured =
			policy.decide(now, avoid, good, neutral);
		if (measured)
			return measured;
		if (!neutral || policy.trial || policy.wanted ||
		    !policy.hasInput || source != policy.current ||
		    now - evidence > 10000u || now - policy.lastFresh > 60u ||
		    policy.attempts >= 3 ||
		    (policy.attempts && now - policy.lastRequest < 45000u) ||
		    spectrum::index(source) < 0)
			return 0;
		const auto q = policy.recent.sum();
		if (q.polls < 1000 || q.loss() < 150)
			return 0;
		// A sustained delivery failure can use a fresh quiet alternative
		// even on a factory-empty journal. Never infer quiet from distance.
		if (spectrum::index(target) < 0 ||
		    !(good & (1u << spectrum::index(target)))) {
			uint8_t quiet =
				policy.candidate(source, now, avoid, good);
			if (quiet && policy.air[spectrum::index(quiet)].floorDb(
					     now) >= 85)
				return quiet;
		}
		int i = spectrum::index(target);
		if (i < 0 || !(good & (1u << i)) || (avoid & (1u << i)) ||
		    policy.air[i].blocked(now))
			return 0;
		return target;
	}
};
inline Channels &channels()
{
	static Channels instance;
	return instance;
}
}
