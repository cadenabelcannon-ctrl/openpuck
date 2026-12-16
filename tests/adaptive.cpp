#include "adaptive_map.h"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace adaptive;
int main()
{
	for (unsigned n = 0; n <= 109; n++)
		assert(curve(n) == unsigned(std::sqrt(n * n * n)));
	Band b;
	b.sample(96);
	b.sample(32);
	assert(b.avg == 95u * 65536 && b.peak == 32u * 65536);
	b.packet(false);
	b.packet(true);
	assert(b.cost(99, 7) == 64000);
	Engine e;
	for (unsigned i = 0; i < 256; i++)
		e.sample(i, 90);
	assert(!primary(2) && !primary(80) && e.pick(0) == 78 &&
	       e.pick(78) == 60);
	e.band(60).packet(false);
	assert(e.pick(78) == 58);
	for (unsigned i = 0; i < 11; i++)
		e.result(0, 74, true, i % 5 == 0, false, i * 4);
	assert(e.due(0, 74, 40) && !e.due(1, 74, 40));
	e.result(0, 74, true, false, false, 44);
	assert(!e.due(0, 74, 44));
	e.result(1, 74, true, true, true, 48);
	assert(e.due(1, 74, 48));
	auto &m = e.move;
	uint32_t t = 0xfffffffa;
	m.start(1, 74, 58, t);
	for (unsigned i = 0; i < 4; i++) {
		m.step = i;
		uint8_t expected[] = { 74, 58, 2, 80 };
		assert(m.tune(t + 9) == expected[i % 2] &&
		       m.tune(t + 10) == expected[i]);
	}
	assert(m.advance(t + 20, 9, true) == Move::Retune);
	assert(m.advance(t + 21, 9, false) == Move::Wait);
	assert(m.advance(t + 22, 10, false) == Move::Commit);
	e.finish(true, t + 22);
	e.result(1, 58, true, true, true, t + 23);
	assert(!e.due(1, 58, t + 23));
	m.start(1, 58, 74, t);
	assert(m.advance(t + 509, 0, false) == Move::Wait &&
	       m.phase == Move::Send);
	assert(m.advance(t + 510, 0, false) == Move::Wait && m.target() == 58 &&
	       m.tune(t + 510) == 74);
	assert(m.advance(t + 1020, 1, false) == Move::Restore);
	e.finish(false, t + 1020);
	assert(e.blocked == 74 && e.pick(58) != 74);
	m.start(1, 58, 76, t);
	assert(m.advance(t, 0, true) == Move::Retune);
	assert(m.advance(t + 100, 0, false) == Move::Wait &&
	       m.phase == Move::Reverse);
	assert(m.advance(t + 101, 0, true) == Move::Restore);
	puts("Adaptive scores, retry history, map rotation, verification, cooldown and rollback passed");
}
