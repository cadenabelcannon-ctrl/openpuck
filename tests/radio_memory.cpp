#include "radio_memory.h"
#include "radio_scheduler.h"
#include "channel_manager.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main()
{
	using namespace transport;
	RadioMemory a = {};
	a.version = 1;
	a.preferred = 80;
	a.slot = 3;
	a.rescue = 1;
	a.engine = 3;
	ChannelSamples samples;
	for (unsigned i = 0; i < 500; i++)
		samples.add(i % 4 != 0, (i & 1) ? 80 : 74, i == 5 ? 180 : 4,
			    i % 5 == 0);
	samples.publish(a.band[0]);
	auto &b = a.band[0];
	assert(b.weight == 2 && b.delivery == 75 && b.freezes == 1 &&
	       b.recovery == 18 && b.retry == 75 && b.signal == 78 &&
	       b.variance == 8);
	a.seal();
	assert(a.valid());
	for (size_t i = 0; i < sizeof a; i++) {
		RadioMemory bad = a;
		reinterpret_cast<unsigned char *>(&bad)[i] ^= 1;
		assert(!bad.valid());
	}
	a.slot = 4;
	a.seal();
	assert(!a.valid());
	Scheduler s;
	unsigned before = 0, after = 0, complete = 0;
	bool armed = false;
	auto tick = [&]() {
		s.tick([&]() { return armed; },
		       [&]() {
			       ++complete;
			       armed = false;
		       },
		       [&]() { ++before; },
		       [&]() {
			       assert(s.run(Grant::Async, [&]() {
				       assert(!s.run(Grant::Control, []() {}));
				       armed = true;
			       }));
		       },
		       [&]() { ++after; });
	};
	tick();
	tick();
	assert(complete == 1 && before == 1 && !after && !armed);
	s.tick([]() { return false; }, []() { assert(false); }, []() {},
	       []() {}, [&]() { ++after; });
	assert(after == 1);
	spectrum::Control p;
	p.flags = 0;
	p.resetWindow(80, 1000);
	for (int i = 0; i < 1600; i++)
		p.observe(0, 80, 1000 + i * 4, i % 4 != 1, false);
	Channels c;
	c.offer(80, 0, 7400);
	assert(!c.choose(p, 7400, 0, 0, true));
	for (unsigned i = 0; i < 8; i++) {
		p.air[spectrum::index(80)].add(72, 7400);
		p.air[spectrum::index(52)].add(90, 7400);
	}
	assert(!c.choose(p, 7400, 0, 0, false));
	assert(!c.choose(p, 7400, 1u << spectrum::index(52), 0, true));
	assert(c.choose(p, 7400, 0, 0, true) == 52);
	puts("Radio record integrity, scheduler exclusion and empty journal recovery passed");
}
