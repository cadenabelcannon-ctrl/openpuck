#include "poll_cycle.h"
#include "radio_search.h"
#include "radio_telemetry.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>

// A single private pipe. Token values stand for distinct packet CRCs.
// The experiment assumes no CRC collisions and no unrelated reports.
struct Ibex {
	unsigned readyAt = 0, queued = 0, delivered = 0, previous = 0, work = 0;
	bool receive(unsigned us, unsigned pid, unsigned token, bool e3)
	{
		if (readyAt && us >= readyAt) {
			if (queued < 2)
				++queued;
			readyAt = 0;
		}
		const unsigned key = token * 4 + (pid & 3);
		if (previous != key) {
			previous = key;
			++work;
			if (delivered && queued)
				--queued;
			if (e3)
				readyAt = us + 2076;
		}
		delivered = queued != 0;
		return delivered;
	}
};
static void verifiedMap()
{
	const uint8_t v1[] = { 0xf3, 1 }, v0[] = { 0xf3, 0 };
	transport::Timeline setup;
	setup.connected(74, true);
	setup.announced();
	setup.started(50);
	setup.response(true);
	auto unknown = setup;
	setup.protocol(v1, 2);
	// Before a matching setup and F3, a verified move keeps normal setup.
	auto noMap = setup;
	noMap.ready = false;
	for (auto t : { unknown, noMap }) {
		t.beginMapMove(74, 52);
		t.connected(52, false);
		t.finishMapMove(52, true, 4);
		assert(!t.ready && t.due(100));
	}
	// Re-establishing v1 later cannot revive a stale move.
	auto returning = setup;
	returning.beginMapMove(74, 52);
	auto discovery = returning, changed = returning, invalid = returning,
	     other = returning;
	returning.connected(52, true);
	returning.announced();
	discovery.discovery(500, true);
	changed.protocol(v0, 2);
	invalid.protocol(v1, 1);
	other.connected(56, false);
	for (auto t : { returning, discovery, changed, invalid, other }) {
		t.protocol(v1, 2);
		t.connected(52, false);
		t.finishMapMove(52, true, 4);
		assert(!t.ready && t.due(100));
	}
	for (unsigned age : { 249, 250, 500 }) {
		auto t = setup;
		t.beginMapMove(74, 52);
		t.connected(52, false);
		t.finishMapMove(52, true, age);
		assert(t.ready == (age < 250));
		t.connected(52, true);
		assert(!t.ready && !t.versionSent && t.due(501));
	}
	// A cancelled group cannot retain the map, even after target input.
	setup.beginMapMove(74, 52);
	setup.connected(52, false);
	setup.finishMapMove(52, false, 4);
	assert(!setup.ready && setup.due(100));
}
int main()
{
	verifiedMap();
	transport::Evidence e;
	for (uint8_t db : { 0, 64, 65, 74, 75, 127 })
		e.sample(db, true);
	assert(e.bad[0] == 1 && e.bad[1] == 2 && e.bad[2] == 1);
	e.sample(75, false);
	assert(e.received[2] == 2 && e.bad[2] == 1);
	assert(e.observe(2, 0xfffffff0, true, false, true));
	assert(e.observe(2, 1, true, false, false));
	assert(!e.observe(2, 84, false, true, false));
	assert(e.resets == 1 && e.finished[1] == 1 && e.delayed[1] == 1);
	assert(!e.observe(2, 85, true, false, true));
	assert(!e.observe(2, 90, true, false, true));
	assert(!e.observe(2, 95, false, true, false));
	assert(e.finished[0] == 1 && !e.delayed[0]);
	assert(e.observe(2, 100, true, false, false));
	assert(!e.observe(0, 105, true, false, true) && !e.finished[0]);
	assert(e.observe(1, 106, true, false, true));
	// A 54-byte input plus a 15-byte status, two 6-byte reports and
	// a 13-byte record (with their TLV headers) exceeds the old limit.
	int idx = 3;
	for (auto n : { 54, 15, 6, 6, 13 }) {
		assert(replyFrame::complete(idx, n, 107));
		idx += 2 + n;
	}
	assert(idx == 107 && idx - 2 <= replyFrame::maximum);
	assert(!replyFrame::complete(3, 54, 58));
	assert(!replyFrame::complete(3, 0, 59));
	for (int end = 3; end <= 130; end++)
		for (int off = 3; off + 1 < end; off++)
			for (int len = 0; len < 256; len++)
				assert(replyFrame::complete(off, len, end) ==
				       (len > 0 && len <= end - off - 2));
	// A lost return path does not imply a lost poll. Reusing
	// the same ID across independent frames would suppress work.
	Ibex held, separate;
	for (unsigned i = 0; i < 125; i++) {
		held.receive(i * 4000, 0, 1, true);
		separate.receive(i * 4000, i, 1, true);
	}
	assert(held.work == 1 && separate.work == 125);
	Ibex pad;
	assert(!pad.receive(0, 0, 1, true));
	assert(!pad.receive(1400, 0, 1, true) && pad.work == 1);
	assert(pad.receive(4000, 1, 1, true));
	assert(pad.receive(5200, 1, 1, true) && pad.work == 2);
	assert(!pad.receive(5500, 1, 2, false) && pad.work == 3);
	assert(pad.receive(8000, 2, 1, true));
	assert(pad.receive(10500, 0, 2, false));
	assert(!pad.receive(12000, 3, 1, true));
	assert(pad.receive(16000, 0, 1, true));

	for (unsigned pid = 0; pid < 4; ++pid) {
		PollCycle c;
		c.begin(0, 74, pid, 0, 0);
		for (unsigned s1 = 0; s1 < 8; ++s1) {
			assert(c.emptyAck(true, 0, s1, true) ==
			       (s1 == c.tag()));
			assert(!c.emptyAck(false, 0, s1, true));
			assert(!c.emptyAck(true, 1, s1, true));
			assert(!c.emptyAck(true, 0, s1, false));
		}
		c.stage = ExchangeStage::Relay;
		assert(!c.emptyAck(true, 0, c.tag(), true));
	}
	// A series of correctly echoed empty ACKs keeps the radio present.
	// The input clock must expire even while the radio stays up.
	adaptive::Search old, now;
	unsigned wrong = 0;
	uint32_t base = 0xfffffff0;
	transport::Timeline log;
	log.seen = true;
	log.last = base;
	for (unsigned ms = 4; ms <= 400; ms += 4) {
		PollCycle c;
		c.begin(0, 74, ms / 4, 0, 0);
		const auto t = base + 1000 * ms;
		bool ack = c.emptyAck(true, 0, c.tag(), true);
		old.observed(74, t, false);
		now.observed(74, t, ack);
		wrong += old.choose(74, t, true) >= 2;
		assert(!now.choose(74, t, true));
		assert(!c.retry(ack, true, true));
		assert(PollCycle::inputCurrent(base + ms, base) == (ms < 300));
		if (ms == 12)
			log.relay(t - 4000);
		log.pollContact(t, ack, false);
	}
	assert(wrong && log.empty == 100 && log.emptyDuringGap == 98 &&
	       log.emptyAfterRelay == 1);
	log.connected(74, true);
	log.announced();
	log.connected(74, false);
	assert(log.versionSent && !log.ready && !log.maps);
	log.connected(52, false);
	assert(log.versionSent);
	log.connected(52, true);
	assert(!log.versionSent);
	// Asymmetric loss. A controller hears the poll, while the receiver
	// misses the ACK. An identical retry must not consume the queue twice.
	for (unsigned fade = 4000; fade < 500000; fade += 4000) {
		Ibex i;
		adaptive::Search s;
		bool restored = false;
		for (unsigned t = 0; t <= fade + 12000 && !restored;
		     t += 4000) {
			bool primaryHeard = false;
			for (unsigned offset = 0; offset <= 1500;
			     offset += 1500) {
				unsigned us = t + offset;
				auto arm = s.choose(74, us, true);
				bool onHome = arm < 2;
				unsigned jobs = i.work;
				bool payload = onHome &&
					       i.receive(us, t / 4000, 1, true);
				if (offset && onHome && primaryHeard)
					assert(i.work == jobs);
				primaryHeard = onHome;
				bool heard = onHome && us >= fade;
				s.observed(74, us, heard);
				if (heard) {
					assert(!s.missing);
					restored = payload;
					break;
				}
			}
		}
		assert(restored);
	}
	printf("400 ms forced empty ACKs: %u off-home selections before, zero after. Queue, duplicate, relay and input expiry tests passed.\n",
	       wrong);
}
