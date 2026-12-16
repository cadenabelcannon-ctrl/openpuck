// Exercise the firmware IRQ and PPI wiring with the same register model
// as input polling. Include delayed interrupt service and stopped clocks.
#include "channel_manager.h"
static void testAuxiliary()
{
	using namespace transport;
	for (unsigned age = 300; age <= 1600; ++age) {
		for (unsigned d = 0; d <= 40; ++d) {
			assert(Scheduler::rendezvous(age, d, false, true, false,
						     true) ==
			       (age >= 500 && age < 1000 && d >= 40));
			assert(Scheduler::rendezvous(age, d, false, true, true,
						     true) ==
			       (age >= 500 && age < 1500 &&
				d >= (age < 1000 ? 40u : 8u)));
			assert(!Scheduler::rendezvous(age, d, true, true, true,
						      true));
			assert(!Scheduler::rendezvous(age, d, false, false,
						      true, true));
			assert(!Scheduler::rendezvous(age, d, false, true, true,
						      false));
		}
	}
	Timeline diag;
	uint8_t f3[] = { 0xf3, 1, 0, 0, 0 };
	assert(diag.protocol(f3, 1) == 255 && diag.protocol(f3, 5) == 1);
	f3[1] = 0;
	assert(diag.protocol(f3, 2) == 0);
	f3[1] = 2;
	assert(diag.protocol(f3, 2) == 255 && diag.versions[2] == 2);
	diag.discovery(531, true);
	diag.discovery(505, false);
	assert(diag.targeted == 2 && diag.earliest == 505 &&
	       diag.deferredMoves == 1);
	selection = POLL_ASYNC;
	pollEngineReset();
	pollEngineSelect(true, true);
	PollCycle c;
	ExchangeResult r;
	expectedSlot = 2;
	uint8_t data[18] = { 0xe1 };
	for (auto type : { ExchangeStage::Beacon, ExchangeStage::Discovery,
			   ExchangeStage::Handoff, ExchangeStage::Survey }) {
		c.begin(2, type == ExchangeStage::Discovery ? 2 : 52, 6, 0, 0);
		c.stage = type;
		assert(pollAsyncArm(c, data, 18) && irqEnabled);
		assert(!pollAsyncArm(c, data, 1));
		assert(!pollAsyncRead(r));
		at(timer.CC[0]);
		event(timer.EVENTS_COMPARE[0]);
		if (type == ExchangeStage::Survey) {
			assert(radio.STATE == 2);
			at(us + 42);
			event(radio.EVENTS_READY);
			assert(radio.EVENTS_RSSIEND);
			at(timer.CC[2]);
			event(timer.EVENTS_COMPARE[2]);
			event(radio.EVENTS_DISABLED);
		} else {
			assert(radio.STATE == 1);
			if (type != ExchangeStage::Handoff)
				assert(rfrx[1] == 6);
			at(us + 150);
			end();
			if (type != ExchangeStage::Beacon) {
				assert(radio.STATE == 2 && !pollAsyncRead(r));
				at(us + 250);
				radio.EVENTS_CRCOK = 1;
				delayIrq = true;
				end();
				delayIrq = false;
				assert(!pollAsyncRead(r));
				if (type == ExchangeStage::Discovery)
					RADIO_IRQHandler();
				else
					at(timer.CC[2] + 220);
			}
		}
		assert(pollAsyncRead(r) && !r.fault && !irqEnabled);
		if (type == ExchangeStage::Discovery ||
		    type == ExchangeStage::Handoff)
			assert(r.reply == POLL_RECEIVED);
		clean();
	}
	assert(stats().watchdog >= 1);
	// A genuine stuck launch may trip opt-in rescue. Signal loss cannot.
	for (bool rescue : { false, true }) {
		pollEngineReset();
		scheduler().rescue = rescue;
		c.begin(2, 52, 3, 0, 0);
		for (int i = 0; i < 15; i++) {
			ms += 4;
			assert(pollEngineSelect(true, true) == POLL_ASYNC);
			assert(pollAsyncArm(c, data, 1));
			at(timer.CC[0]);
			event(timer.EVENTS_COMPARE[0]);
			at(us + 92);
			end();
			at(timer.CC[2]);
			event(timer.EVENTS_COMPARE[2]);
			event(radio.EVENTS_DISABLED);
			assert(pollAsyncRead(r) && !r.fault &&
			       !scheduler().tripped);
		}
		for (int i = 0; i < 3; i++) {
			ms += 600;
			assert(pollEngineSelect(true, true) == POLL_ASYNC);
			assert(pollEngineDue(0) && pollAsyncArm(c, data, 1));
			ms += 7;
			assert(pollAsyncRead(r) && r.fault);
			assert(scheduler().tripped == (i == 2 && rescue));
			clean();
		}
		assert(pollEngineSelect(true, true) ==
		       (rescue ? POLL_CONTROL : POLL_ASYNC));
	}
	pollEngineReset();
	scheduler().rescue = false;
	puts("Link6 IRQ, beacons, handoff, survey, delayed IRQ, silence and rescue passed");
}
static void testPolicy6()
{
	using namespace transport;
	Scheduler s;
	for (unsigned mask = 1; mask < 16; mask++) {
		unsigned heard[2] = {};
		for (unsigned j = 0; j < 8; j++)
			heard[j % 2] |= 1u
					<< s.advertise(j % 2, mask, 0, false);
		assert(heard[0] == mask && heard[1] == mask);
	}
	assert(s.advertise(true, 15, 3, true) == 3);
	for (int i = 0; i < 5; i++)
		s.link[0].observe(i * 4, true, true, false);
	assert(s.link[0].state == State::Healthy);
	assert(s.choose(0, true, true, 0, 0, true, true, true) == Job::Scan);
	assert(s.choose(0, true, true, 30, 205, true, false, false) ==
	       Job::None);
	assert(s.choose(0, true, true, 30, 205, true, true, false) ==
	       Job::Session);
	assert(s.choose(0, true, true, 30, 205, true, true, true) ==
	       Job::Discovery);
	s.link[0].observe(20, false, false, false);
	assert(s.link[0].state == State::Degrading);
	assert(s.choose(0, true, true, 0, 0, true, true, true) == Job::None);
	s.link[0].observe(60, false, false, false);
	assert(s.link[0].state == State::Recovery &&
	       s.link[0].extraRetry(320) && !s.link[0].extraRetry(1016));
	s.link[0].observe(61, false, true, false);
	assert(s.link[0].state == State::Reacquire);
	s.link[0].observe(64, true, true, true);
	assert(s.link[0].state == State::Verify);
	Channels ch;
	spectrum::Control policy;
	for (unsigned i = 0; i < 1200; i++)
		policy.observe(0, 80, i * 4, i % 5 != 0, false);
	ch.offer(80, 52, 4800);
	auto bit = 1 << spectrum::index(52);
	assert(!ch.choose(policy, 4800, 0, 0, true));
	assert(!ch.choose(policy, 4800, bit, bit, true));
	assert(!ch.choose(policy, 4800, 0, bit, false));
	assert(ch.choose(policy, 4800, 0, bit, true) == 52);
	Stats t;
	auto &a = t.slot[0];
	const uint32_t origin = 0xffff8000;
	auto frame = [&](uint32_t at, bool timeout, bool bad, bool valid,
			 bool fresh) {
		a.attempt(origin + at - 300, origin + at, at / 1000, 80,
			  timeout, bad, valid, fresh, false, false);
	};
	frame(0, false, false, true, true);
	frame(5000, true, false, false, false);
	frame(9000, false, true, false, false);
	frame(13000, false, false, true, false);
	frame(107000, false, false, true, true);
	a.queued(4000, origin + 111000);
	for (unsigned i = 1; i <= 4; i++)
		frame(107000 + i * 4000, false, false, true, true);
	auto &g = a.history[0];
	assert(a.count == 1 && g.miss == 5 && g.bad == 9 && g.valid == 13 &&
	       g.fresh == 107 && g.usb == 111 && g.stable == 123 &&
	       g.longest == 65535);
	for (unsigned i = 1; i <= 999; i++)
		a.queued(i <= 990 ? 240 : 15000, 0);
	assert(a.quantile(990) == 250 && a.quantile(999) == 15250);
	for (unsigned i = 1; i <= 10; i++)
		frame(123000 + i * 150000, false, false, true, true);
	uint8_t out[recordSize + 2] = {};
	a.lastRxUs = 0xffff0000u;
	a.retryResult(2, 52, a.lastRxUs + 53000, true, true);
	a.primary(52, a.lastRxUs + 56000, true);
	a.retryResult(3, 52, a.lastRxUs + 68000, true, true);
	a.primary(52, a.lastRxUs + 79000, true);
	assert(a.follow[1].next == 1 && a.follow[1].fresh == 1 &&
	       a.follow[2].next == 0);
	a.connected(52, true);
	for (unsigned i = 0; i < 3; i++) {
		assert(a.due(i * 40));
		a.started(i * 40);
		a.response(false);
		assert(!a.due(i * 40 + 39));
	}
	assert(!a.due(130));
	a.connected(74, false);
	assert(a.due(130));
	a.started(130);
	a.response(true);
	assert(!a.due(170));
	a.connected(74, true);
	assert(a.due(170) && !a.ready);

	t.save(out + 1, 0, 3, 2);
	assert(!out[0] && !out[recordSize + 1] && out[1] == 1 && out[3] == 42 &&
	       out[6] == 11 && out[46] == 5 && out[47] == 46 && out[54] == 1 &&
	       out[56] == 1 && out[58] == 1 && out[78] == 1 && out[84] == 1 &&
	       out[94] == 10 && out[95] == 46 && out[142] == 9 &&
	       out[166] == 2 && out[214] == 2 && out[238] == 3);
	puts("Link6 all bond masks, deadline priority, recovery, channel gates, freeze timeline and timer wrap passed");
}
