#pragma once
#include "link5.h"
namespace link6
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
	uint8_t choose(link5::Control &policy, uint32_t now, uint16_t avoid,
		       uint16_t good, bool neutral)
	{
		const uint8_t measured =
			policy.decide(now, avoid, good, neutral);
		if (measured)
			return measured;
		if (!neutral || policy.trial || policy.wanted ||
		    !policy.hasInput || source != policy.current || !target ||
		    now - evidence > 10000u || now - policy.lastFresh > 60u ||
		    policy.attempts >= 3 ||
		    (policy.attempts && now - policy.lastRequest < 45000u) ||
		    link5::index(source) < 0)
			return 0;
		int i = link5::index(target);
		if (i < 0 || !(good & (1u << i)) || (avoid & (1u << i)) ||
		    policy.air[i].blocked(now))
			return 0;
		const auto q = policy.recent.sum();
		return q.polls >= 1000 && q.loss() >= 150 ? target : 0;
	}
};
inline Channels &channels()
{
	static Channels instance;
	return instance;
}
}
