#include "adaptive_map.h"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace adaptive;
// Independent Ibex queue model. The phase offset represents unobserved
// requests or a different last-success reference at the controller.
static void fadeTests()
{
	unsigned trials = 0, worst = 0;
	for (unsigned fade = 20000; fade <= 450000; fade += 5000) {
		for (unsigned offset = 0; offset < 39000; offset += 500) {
			Search s;
			const uint32_t epoch = 0xffff0000u;
			s.observed(74, epoch, false);
			bool heard = false;
			for (unsigned us = 0; us < 500000; us += 2000) {
				uint8_t arm = s.choose(74, epoch + us, true);
				if (us < fade)
					continue;
				unsigned ticks =
					(us + offset) * 32768ull / 1000000;
				unsigned listen = (ticks - 328) / 426 % 3;
				// Treat the primary as continuously blocked.
				if (arm >= 2 && arm == 2 + listen) {
					heard = true;
					if (us - fade > worst)
						worst = us - fade;
					s.observed(74, epoch + us, true);
					assert(!s.choose(74, epoch + us + 2000,
							 true));
					break;
				}
			}
			assert(heard);
			trials++;
		}
	}
	printf("%u synthetic fades recovered, worst extra wait %u us in this model\n",
	       trials, worst);
	Search s;
	s.observed(74, 0, false);
	assert(!s.choose(74, 10009, true) && !s.choose(74, 10010, false));
	assert(s.choose(74, 10010, true) == 2 &&
	       s.choose(74, 12000, true) == 3 &&
	       s.choose(74, 14000, true) == 1);
	assert(!s.choose(74, 500000, true) && !s.choose(74, 12000, true));
	s.observed(74, 510000, true);
	assert(!s.expired);
}
// A radio transaction can span many D polls when the controller is
// unreachable. Each home attempt is still evidence about that frequency.
static void transactionTests()
{
	Engine e;
	auto &b = e.band(52);
	for (unsigned i = 1; i <= 3; ++i) {
		e.result(0, 52, false, true, false, 4 * i);
		assert(!e.due(0, 52, 4 * i));
	}
	e.result(0, 52, true, false, false, 16);
	assert(b.total == 7 && b.bad == 6);
	assert(e.history[0] == 1 && !e.due(0, 52, 16));
	e.result(0, 52, true, true, false, 20);
	e.result(0, 52, false, false, false, 24);
	e.result(0, 52, true, false, false, 28);
	assert(e.history[0] == 7 && e.due(0, 52, 28));
	// A new silence disarms a previously pending decision.
	e.result(0, 52, false, true, false, 32);
	assert(!e.due(0, 52, 32));
	e.result(0, 52, true, false, false, 36, false, true);
	assert(!e.due(0, 52, 36) && !e.failedHome);
	e.result(0, 52, true, false, false, 540);
	assert(!e.due(0, 52, 540) && !e.history[0]);

	// A retry launched from a backup to another backup never
	// contributes evidence against home.
	Engine a;
	a.result(1, 74, false, true, true, 8, true);
	a.result(1, 74, true, true, true, 12, true);
	assert(!a.band(74).total && !a.history[1]);
	assert(a.due(1, 74, 12) && !a.due(0, 74, 12));
	a.result(1, 74, true, true, false, 16, true);
	assert(a.band(74).total == 1 && !a.band(74).bad && !a.history[1]);
	a.result(1, 74, true, true, true, 20, false);
	assert(a.band(74).bad == 1 && a.history[1] == 1);
	a.result(1, 74, false, false, true, 24, true);
	assert(!a.due(1, 74, 24));
	a.result(1, 74, false, true, false, 28, true);
	a.result(1, 74, true, false, false, 32);
	assert(a.history[1] == 3);
	a.result(1, 74, true, false, true, 36, true, true);
	assert(!a.due(1, 74, 36));
	a.result(1, 74, true, false, true, 40, true);
	assert(a.due(1, 74, 40));

	// Hold two outstanding fades across a millisecond timer wrap.
	Engine w;
	const uint32_t t = 0xfffffff0u;
	w.result(0, 74, false, true, false, t);
	w.result(1, 74, false, true, false, t);
	w.result(0, 74, true, false, false, t + 30);
	assert(w.history[0] == 1 && w.failedHome == 2);
	w.result(1, 52, true, false, false, t + 32);
	assert(!w.history[1] && !w.failedHome);
	w.result(0, 74, false, true, false, t + 34);
	w.result(0, 74, true, false, false, t + 530);
	assert(!w.history[0] && !w.failedHome);
	w.result(1, 52, false, true, false, t + 540);
	w.move.start(0, 74, 52, t + 544);
	w.finish(true, t + 600);
	assert(!w.failedHome && !w.pending && !w.alternate);
}

// A failed home exchange can be short (an immediate retry succeeds)
// or span three unanswered poll/retry pairs before a clean poll.
// Exhaust all 11-bit histories with both loss shapes.
static void historyReplay()
{
	for (unsigned shape = 0; shape < 2; ++shape) {
		for (unsigned mask = 0; mask < 2048; ++mask) {
			Engine e;
			uint32_t now = 1000;
			unsigned losses = 0;
			for (unsigned i = 0; i < 11; ++i) {
				const bool loss = mask & (1u << i);
				if (shape && loss) {
					for (unsigned j = 0; j < 3; ++j) {
						now += 4;
						e.result(0, 74, false, true,
							 false, now);
						assert(!e.due(0, 74, now));
					}
				}
				now += 4;
				e.result(0, 74, true, loss && !shape, false,
					 now);
				losses += loss;
				assert(e.due(0, 74, now) == (losses >= 3));
			}
			assert(e.band(74).bad == losses * (shape ? 6u : 1u));
			assert(e.band(74).total == 11 + e.band(74).bad);
		}
	}
}

static void evidenceTests()
{
	const uint32_t t = 0xffffff00u;
	Band b;
	b.penalize(t);
	assert(b.loss(t + 59999) == 100);
	assert(b.loss(t + 60000) == 90);
	assert(b.loss(t + 120000) == 81);
	assert(b.loss(t + 44 * 60000u) == 0);
	assert(b.total == 10 && b.bad == 10);
	// Half a second of new observations replaces stale history.
	b.packet(false, t + 600000u);
	b.packet(true, t + 600250u);
	b.packet(true, t + 600500u);
	assert(b.total == 13 && b.bad == 11);
	b.packet(true, t + 600504u);
	assert(b.total == 4 && b.bad == 1);
	assert(b.loss(t + 600504u) == 25);
	b.packet(false, t + 600508u);
	b.packet(true, t + 602000u);
	b.packet(true, t + 602400u);
	b.packet(true, t + 602504u);
	assert(b.total == 3 && !b.bad);
	for (unsigned i = 0; i < 100000; ++i)
		b.packet(false, i);
	assert(b.bad <= b.total && b.total <= 1024 && b.loss(100000) == 100);

	Engine e;
	e.sample(10, 98);
	e.sample(32, 98);
	e.band(10).penalize(0);
	for (unsigned i = 0; i < 20; ++i)
		e.band(32).packet(i == 0, 60000);
	assert(e.pick(70, 60000) == 10);
	assert(e.pick(70, 60000) == 10 && e.band(10).bad == 10);
	e.blocked = 10;
	assert(e.pick(70, 3600000) == 32);
}

int main()
{
	transactionTests();
	evidenceTests();
	fadeTests();
	historyReplay();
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
		assert(m.tune(t + 9) == expected[i % 2]);
	}
	assert(m.tune(t + 10) == 74);
	for (unsigned i = 0; i < 4; i++) {
		m.step = i;
		uint8_t expected[] = { 74, 58, 2, 80 };
		assert(m.tune(t + 10) == expected[i]);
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
