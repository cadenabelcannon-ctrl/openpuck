// Runs the shipped slot dispatch against a controller with a two-entry report
// queue, a per-packet duplicate check (ID plus CRC) and a home/2/80 search.
// The controller side models the hypothesis in RADIO-RE.md. With bare E3
// packets the opcode and PID stand in for the duplicate key. Rumble, real
// packet parsing and fading in a room are outside the scope of this model.
#define main registerModelMain
#include "link3_peripherals.cpp"
#undef main


struct Pad {
	uint32_t rx = 0, readyAt = 0, id = 1;
	uint8_t q[2] = {}, n = 0;
	bool sent = false, dupResets = false;
	int key = -1;
	uint32_t dups = 0;
	uint8_t channel(uint32_t t) const
	{
		const uint32_t age = t - rx;
		if (age < 10010)
			return 52;
		if (age >= 500000)
			return 0;
		const uint8_t list[] = { 2, 80, 52 };
		return list[(age - 10010) / 13000 % 3];
	}
	// Returns the report ID in the reply, or 0 for an empty ACK.
	uint8_t hear(uint32_t t, uint8_t s1, uint8_t op)
	{
		if (readyAt && (int32_t)(t - readyAt) >= 0) {
			if (n < 2) {
				if (!(++id & 255))
					++id;
				q[n++] = id;
			}
			readyAt = 0;
		}
		const int k = op * 8 + ((s1 >> 1) & 3);
		if (k == key) {
			++dups;
			if (dupResets)
				rx = t;
			return sent ? q[0] : 0;
		}
		key = k;
		rx = t;
		if (sent && n) {
			q[0] = q[1];
			--n;
		}
		if (op == 0xe3)
			readyAt = t + 2076;
		sent = n != 0;
		return sent ? q[0] : 0;
	}
};
// A fixed generator keeps the traces portable across libc versions.
static uint32_t draw(uint32_t &state)
{
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	return state;
}

struct Outcome {
	unsigned valid[3] = {}, fresh[3] = {}, tries[3] = {}, gaps[4] = {};
	unsigned sameId = 0, stale = 0, fades = 0;
};
// down = poll lost on home during a fade, up = reply lost on home,
// side = loss each way on 2 and 80.
static Outcome run(double down, double up, double side, bool dupResets,
		   unsigned frames, unsigned shortest, unsigned span)
{
	uint32_t fades = 7, loss = 31;
	memset(modelSequence, 0, sizeof modelSequence);
	memset(g_rfHopInputReportSeq, 0, sizeof g_rfHopInputReportSeq);
	pollEngineReset();
	policy = spectrum::Control();
	policy.flags = spectrum::Timing;
	transport::stats() = transport::Stats();
	adaptive::engine() = adaptive::Engine();
	memset(g_pollPid, 0, sizeof g_pollPid);
	memset(g_connReplyMs, 0, sizeof g_connReplyMs);
	memset(g_slot, 0, sizeof g_slot);
	g_slot[0].used = true;
	expectedSlot = 0;
	exchange = PollCycle();
	Pad pad;
	pad.dupResets = dupResets;
	Outcome o;
	// Keep both clocks moving forward between runs.
	static uint32_t epoch = 5000;
	ms = epoch;
	at(epoch * 1000);
	const uint32_t base = epoch;
	epoch += frames * 4 + 20000;
	pad.rx = us;
	g_connSt = 1;
	rfConnStep();
	assert(radioInFlight());
	uint32_t target = timer.CC[0], fadeAt = us + 400000, fadeEnd = 0,
		 last = us;
	bool counted = true;
	for (unsigned f = 0; f < frames; ++f) {
		if (f) {
			ms = base + f * 4;
			if ((int32_t)(target - us) > 1750)
				at(target - 1750);
			rfConnStep();
		}
		while (radioInFlight()) {
			at(timer.CC[0]);
			const uint32_t t = us;
			if (!fadeEnd && (int32_t)(t - fadeAt) >= 0) {
				fadeEnd = t + shortest + draw(fades) % span;
				++o.fades;
				counted = false;
			}
			if (fadeEnd && (int32_t)(t - fadeEnd) >= 0 && counted) {
				fadeEnd = 0;
				fadeAt = t + 200000 + draw(fades) % 40000;
			}
			const bool fading = fadeEnd &&
					    (int32_t)(t - fadeEnd) < 0;
			const bool home = tuned == 52;
			const double pd = home ? (fading ? down : 0) : side;
			const double pu = home ? (fading ? up : 0) : side;
			const uint8_t s1 = rfrx[1], op = rfrx[2];
			event(timer.EVENTS_COMPARE[0]);
			at(us + 92);
			end();
			const bool heard = pad.channel(t) == tuned &&
					   draw(loss) >= pd * 4294967296.0;
			const uint32_t before = pad.dups;
			const uint8_t id = heard ? pad.hear(t, s1, op) : 0;
			const bool back = heard && draw(loss) >= pu * 4294967296.0;
			const int arm = op != 0xe3 ? -1 :
						     exchange.sampleArm - 1;
			const uint32_t seq = g_rfHopInputReportSeq[0];
			if (back) {
				at(us + 28);
				event(radio.EVENTS_ADDRESS);
				at(us + 50);
				rfrx[0] = id ? 46 : 0;
				rfrx[1] = s1;
				rfrx[2] = id ? 0xf1 : 0;
				rfrx[3] = id;
				radio.EVENTS_CRCOK = 1;
				end();
			} else {
				const unsigned edge =
					transport::mailbox.gated ? 3 : 2;
				at(timer.CC[edge]);
				event(timer.EVENTS_COMPARE[edge]);
				event(radio.EVENTS_DISABLED);
			}
			rfAsyncService();
			const bool fresh = g_rfHopInputReportSeq[0] != seq;
			if (arm >= 0) {
				++o.tries[arm];
				o.valid[arm] += back;
				o.fresh[arm] += fresh;
				if (arm && back && !fresh) {
					++o.stale;
					o.sameId += pad.dups != before;
				}
			}
			if (fresh) {
				const uint32_t gap = us - last;
				if (!counted) {
					if (gap > 12000) {
						++o.gaps[gap < 40000  ? 0 :
							 gap < 100000 ? 1 :
							 gap < 500000 ? 2 :
									3];
					}
					if ((int32_t)(t - fadeEnd) >= 0)
						counted = true;
				}
				last = us;
			}
		}
		target += 4000;
	}
	return o;
}
// The same backup opportunity can follow two different receive histories.
// Check both for every on-air PID, including a wrap of the host counter.
static void checkWrap(uint8_t p, bool heardNext)
{
	Pad pad;
	PollIdGuard guard, peer;
	PollCycle c;
	uint8_t next = p;
	pad.hear(4000, pollS1(p - 1), 0xe3);
	c.begin(0, 52, next++, 0, 0);
	const auto last = pad.hear(8000, c.tag(), 0xe3);
	assert(last);
	guard.observe(c, true, c.tag(), next);
	for (int i = 1; i <= 3; ++i) {
		c.begin(0, 52, next++, 0, 0);
		guard.begin(c);
		assert(c.tag() == pollS1(p + i));
		if (i == 1 && heardNext)
			pad.hear(12000, c.tag(), 0xe3);
		guard.observe(c, false, c.tag(), next);
		guard.observe(c, true, c.tag() ^ 2, next);
	}
	c.begin(0, 52, next++, 0, 0);
	c.firstBackup = true;
	assert(pad.channel(24000) == 2);
	auto other = c;
	peer.begin(other);
	assert(other.tag() == pollS1(p));
	auto home = c;
	home.firstBackup = false;
	auto held = guard;
	held.begin(home);
	assert(home.tag() == pollS1(p));
	guard.begin(c);
	const uint8_t sent = c.tag();
	assert(sent == pollS1(p + 2));
	assert(c.retry(false, true, true) && c.tag() == sent);
	const auto answer = pad.hear(24000, sent, 0xe3);
	assert(answer && answer != last && !pad.dups);
	guard.observe(c, false, sent, next);
	assert(pollS1(next) == pollS1(p + 1));
	auto missed = guard;
	auto later = other;
	for (int i = 1; i <= 4; ++i) {
		later.pid = p + i;
		missed.begin(later);
		assert(later.tag() == pollS1(p + i));
	}
	guard.observe(c, true, sent, next);
	assert(pollS1(next) == pollS1(p + 3));
	assert(pad.channel(28000) == 52);
	const auto fresh = pad.hear(28000, pollS1(next), 0xe3);
	assert(fresh && fresh != answer && !pad.dups);
}

int main()
{
	for (int i = 252; i <= 255; ++i) {
		checkWrap(i, false);
		checkWrap(i, true);
	}
	timer.PRESCALER = 4;
	at(1000000);
	assert(pollEngineSelect(false, true) == POLL_ASYNC);
	modelFreshness = true;
	struct {
		const char *name;
		double down, up, side;
	} cases[] = { { "poll lost at home, clean 2/80", 1, 1, 0 },
		      { "reply lost at home, clean 2/80", 0, 1, 0 },
		      { "half of each lost, clean 2/80", .5, .5, 0 },
		      { "80% of each lost, clean 2/80", .8, .8, 0 },
		      { "poll lost at home, 2/80 lose 50%", 1, 1, .5 },
		      { "80% each lost, 2/80 lose 50%", .8, .8, .5 } };
	const unsigned lengths[][2] = { { 8000, 32000 }, { 40000, 110000 } };
	unsigned fresh2 = 0, fresh80 = 0;
	for (auto &len : lengths)
		for (bool reset : { false, true })
			for (auto &c : cases) {
				const Outcome o = run(c.down, c.up, c.side,
						      reset, 60000, len[0],
						      len[1]);
				printf("%3u-%3u ms %-33s dupResets=%d | ch2 %5.1f%% of %5u  ch80 %5.1f%% of %5u  home %5.1f%% of %4u fresh | stale %5u dup %5u | per 1000 fades: 40-99 ms %4.0f, 100+ ms %4.0f\n",
				       len[0] / 1000, (len[0] + len[1]) / 1000,
				       c.name, reset,
				       100. * o.fresh[1] /
					       (o.valid[1] ? o.valid[1] : 1),
				       o.valid[1],
				       100. * o.fresh[2] /
					       (o.valid[2] ? o.valid[2] : 1),
				       o.valid[2],
				       100. * o.fresh[0] /
					       (o.valid[0] ? o.valid[0] : 1),
				       o.valid[0], o.stale, o.sameId,
				       1000. * o.gaps[1] / o.fades,
				       1000. * (o.gaps[2] + o.gaps[3]) /
					       o.fades);
				const unsigned valid = o.valid[1] + o.valid[2];
				fresh2 += o.fresh[1];
				fresh80 += o.fresh[2];
				assert(o.fades > 300);
				if (c.down == 1 && !c.side) {
					assert(o.fresh[1] > 300);
					assert(!o.gaps[1] && !o.gaps[2] && !o.gaps[3]);
				}
				assert(o.stale * 50 <= valid);
			}
	assert(fresh2 > 500 && fresh80 > 500);
}
