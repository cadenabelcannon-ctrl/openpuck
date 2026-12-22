// The production dispatch and completion functions run on the register
// model. Stub unrelated UI, telemetry, decoder and legacy radio entry points.
static const int NSLOT = 4, MODE_SW_PRO = 4, RF_CH_IDLE = 0;
static bool modeValid(uint8_t m)
{
	return m <= 12;
}
static const int RADIO_MODE_MODE_Ble_2Mbit = 4, RELAY_FRAME_SIZE = 48;
static int g_usbMode = MODE_SW_PRO, g_curSlot = -1;
static bool g_slotPoweredOff[4], g_e7announce, g_pollGet, g_rfHost = true;
static bool g_rfChGroupActive;
static uint8_t g_channelLock, g_rfChHandoffState;
static uint8_t g_sessCh = 52, g_connSt, g_connStep, g_e7b, g_getParam,
	       g_pollPid[4];
static uint32_t g_stF1[4], g_stRelay[4], g_connReplyMs[4], g_stPoll[4],
	g_connPoll;
static uint32_t g_rfHopInputReportSeq[4], g_lastPollUs, g_lastSessBeacon;
static uint32_t g_pollDtCnt, g_pollDtSum, g_chF1[1], g_rxWin = 1200;
static int g_e3mode = 1, g_mode = 4, g_crccnf = 2;
static uint32_t g_pcnf0 = 0x30008, g_pcnf1 = 0x1040060;
static struct {
	bool used;
} g_slot[4];
static struct {
	void println(const char *)
	{
	}
} Serial;
static unsigned counts[4], bursts, captures, failures;
static bool linkStatsPoll(uint8_t, bool, bool, uint32_t, uint8_t, PollMode mode,
			  bool recovery)
{
	++counts[mode];
	bursts += recovery;
	return false;
}
static void observeCohort(int, bool, bool, uint32_t)
{
}
static uint8_t crcPolicy()
{
	return 2;
}
static void link4Attempt(uint8_t, uint8_t, bool, bool, bool, bool, uint32_t,
			 uint8_t)
{
}
static void link3Fault(int)
{
	++failures;
}
static void link3Launch(int, uint32_t)
{
}
static void streamCapture(int, uint32_t)
{
	++captures;
}
static void rfLinkQualityNotePoll(int, bool)
{
}
static bool anySlotLinkUp()
{
	return false;
}
static void rfConnQueueHapticRelay()
{
}
static bool rfConnFlushRelay(int, int)
{
	return false;
}
static bool pendingBuzz;
static uint8_t rfTakeRelay(uint8_t *p, bool, bool pollOnly = false)
{
	if (pollOnly && pendingBuzz) {
		pendingBuzz = false;
		memset(p, 0, 13);
		p[0] = 0xe3;
		p[1] = 10;
		p[2] = 5;
		p[3] = 0x80;
		p[4] = 4;
		return 13;
	}
	return 0;
}
static uint8_t rfConnTx(int, int, uint8_t *, int, int = 0)
{
	assert(selection == POLL_CONTROL);
	return 1;
}
// In the queue replay only, byte 3 is a synthetic sequence token.
// The actual F1 parser is tested separately.
static bool modelFreshness;
static uint8_t modelSequence[NSLOT];
static uint8_t rfDecodeReply(int k, int, int, bool got, bool ok,
			     const uint32_t *receivedUs)
{
	if (!got || !ok || !rfrx[0])
		return 0;
	g_connReplyMs[k] = ms;
	++g_stF1[k];
	if (!modelFreshness || rfrx[3] != modelSequence[k]) {
		++g_rfHopInputReportSeq[k];
		assert(receivedUs);
		streamCapture(k, *receivedUs);
	}
	modelSequence[k] = rfrx[3];
	return 46;
}
#include "channel_policy.h"
static spectrum::Control policy;
static PollCycle exchange;

static void finishAuxiliary(const ExchangeResult &)
{
	assert(false);
}
#include "radio_memory.h"
RadioMemory radioMemory;
void radioBeat(uint8_t, uint8_t, uint8_t, bool)
{
}
static void observeRadio(uint8_t, uint8_t, bool, bool, uint32_t)
{
}
#define firmwareMicros micros
#include "dispatch.inc"
#undef firmwareMicros

static void testModeSession(bool timing)
{
	pollEngineReset();
	policy.flags = timing ? spectrum::Timing : 0;
	ms = 5000;
	at(5000000);
	g_slot[0].used = g_slot[1].used = g_slot[2].used = true;
	rfConnStep();
	uint32_t target = us + 24;
	unsigned answers[2] = {};
	bool late = false, offRotated = false;
	unsigned maps = 0, versions = 0, beforeEmpty = 0;
	for (int n = 0; n < 5000; n++) {
		// Start on controller 3. Inject three short fades, then a
		// two-second loss. Only controller 1 answers after the loss.
		ms = 5000 + n * 4;
		if (n == 400)
			beforeEmpty = captures;
		if (n == 2000)
			pendingBuzz = true;
		if (n == 1602)
			adaptive::engine().hunt.begin(0, 52, 8);
		if (n == 1800)
			policy.flags = spectrum::Timing;
		if (!n)
			at(target - 24);
		else {
			assert((int32_t)(target - us) >= 24);
			if ((int32_t)(target - us) > 1750)
				at(target - 1750);
		}
		// After 250 silent periods (1 s) scanning resumes.
		expectedSlot = n < 2	 ? n :
			       n < 1249	 ? 2 :
			       n <= 1501 ? (n - 1249) % 3 :
					   0;
		rfConnStep();
		assert(radioInFlight() && g_curSlot == expectedSlot);
		bool good = n >= 2 && !(n >= 1000 && n < 1500) &&
			    !(n >= 200 && n < 350 && n % 50 < 12) &&
			    (n < 1500 || g_curSlot == 0);
		assert(timer.CC[0] == target);
		unsigned attempts = 0;
		while (radioInFlight()) {
			if (exchange.stage == ExchangeStage::Peer) {
				assert(g_curSlot != expectedSlot);
				expectedSlot = g_curSlot;
				at(timer.CC[0]);
				event(timer.EVENTS_COMPARE[0]);
				at(us + 92);
				end();
				const unsigned edge =
					transport::mailbox.gated ? 3 : 2;
				at(timer.CC[edge]);
				event(timer.EVENTS_COMPARE[edge]);
				event(radio.EVENTS_DISABLED);
				rfAsyncService();
				continue;
			}
			if (exchange.stage == ExchangeStage::Map) {
				bool version = exchange.opcode == 0xe7;
				if (version) {
					++versions;
					assert(tuned == 52 && rfrx[0] == 3 &&
					       rfrx[2] == 0xe7 && !rfrx[3] &&
					       rfrx[4] == 1);
				} else
					assert(tuned == 52 && rfrx[0] == 4 &&
					       rfrx[2] == 0xe4 &&
					       rfrx[3] == 52 && rfrx[4] == 2 &&
					       rfrx[5] == 80);
				assert(timer.CC[2] - target < 4000);
				at(timer.CC[0]);
				event(timer.EVENTS_COMPARE[0]);
				at(us + 92);
				end();
				at(us + 120);
				event(radio.EVENTS_ADDRESS);
				at(us + 170);
				rfrx[0] = 0;
				if (!version && !maps++)
					rfrx[1] ^= 2;
				radio.EVENTS_CRCOK = 1;
				end();
				rfAsyncService();
				if (version)
					assert(!transport::stats()
							.slot[g_curSlot]
							.ready);
				if (maps == 1)
					assert(!transport::stats()
							.slot[2]
							.ready);
				continue;
			}
			assert(++attempts <= 2);
			if (n == 2000) {
				assert(!pendingBuzz && rfrx[0] == 13 &&
				       rfrx[2] == 0xe3 && rfrx[4] == 5 &&
				       rfrx[5] == 0x80 && rfrx[6] == 4);
			}
			if (attempts == 2) {
				assert(!transport::mailbox.gated);
				assert(timer.CC[0] ==
				       us + 24 +
					       (!timing && n < 1800 ?
							0 :
							exchange.retryOffset));
				assert(timer.CC[2] - target < 4000);
			}
			at(timer.CC[0]);
			event(timer.EVENTS_COMPARE[0]);
			at(us + 92);
			end();
			assert(exchange.channel == 52 && g_sessCh == 52);
			if (attempts == 1 && n < 200)
				assert(tuned == 52);
			if (n >= 1602 && n <= 1604) {
				assert(exchange.reconciling);
				assert(tuned == (attempts == 1 ? 52 :
						 n == 1603     ? 2 :
								 8));
				good = attempts == 2 && n >= 1603;
			} else if (tuned != 52) {
				assert(transport::stats().slot[g_curSlot].ready);
				if (n >= 1000 && n < 1249)
					assert(n < 1125);
				if (n > 1100 && n < 1124)
					late = true;
				assert(tuned == 2 || tuned == 80);
				good = false;
				if (n >= 200 && n < 350 &&
				    n % 50 >= (tuned == 2 ? 4 : 7) &&
				    !answers[tuned == 80]) {
					answers[tuned == 80]++;
					good = true;
				}
			}
			// Two identical 24 ms fades. Only channel 52 is audible.
			if ((n >= 540 && n < 546) || (n >= 580 && n < 586)) {
				if (n < 546)
					assert(tuned == 52);
				else if (tuned != 52)
					offRotated = true;
				good = false;
			}
			if (!good && n >= 540 && n < 586 && tuned == 52) {
				at(us + 120);
				event(radio.EVENTS_ADDRESS);
				at(us + 170);
				radio.EVENTS_CRCERROR = 1;
				end();
			} else if (good && !(n >= 1800 && n % 8 == 0 &&
					     attempts == 1)) {
				at(us + 120);
				event(radio.EVENTS_ADDRESS);
				at(us + 170);
				if (n == 1812 || n == 1813) {
					at(us + 400);
					rfrx[0] = n == 1812 ? 128 : 97;
					rfrx[2] = 0xf1;
				}
				if (n >= 400 && n < 501) {
					assert(attempts == 1 && tuned == 52);
					rfrx[0] = 0;
				}
				radio.EVENTS_CRCOK = 1;
				end();
			} else {
				const unsigned edge =
					transport::mailbox.gated ? 3 : 2;
				at(timer.CC[edge]);
				event(timer.EVENTS_COMPARE[edge]);
				event(radio.EVENTS_DISABLED);
			}
			modelPeer = (peers | probe) ?
					    __builtin_ctz(peers | probe) :
					    -1;
			rfAsyncService();
		}
		if (n >= 400 && n < 501) {
			assert(captures == beforeEmpty);
			assert(g_connReplyMs[2] == ms);
			assert(!adaptive::engine().search[2].missing);
			assert(transport::stats().slot[2].empty == n - 399);
		}
		if ((n >= 540 && n < 546) || (n >= 580 && n < 586)) {
			assert(g_connReplyMs[2] ==
			       5000 + 4 * (n < 546 ? 539 : 579));
			assert(adaptive::engine().search[2].missing ==
			       (n >= 580));
		}
		if (n == 587) {
			auto &ev = transport::stats().slot[2].evidence;
			assert(offRotated && ev.finished[0] == 1 &&
			       ev.finished[1] == 1);
		}
		if (n == 1603)
			assert(!adaptive::engine().hunt.found);
		if (n == 1604) {
			assert(adaptive::engine().hunt.found == 8);
			assert(transport::stats().slot[0].moves.probes == 3);
			adaptive::engine().hunt.cancel();
		}
		clean();
		target += 4000;
	}
	assert(late && maps >= 3 && versions == 2);
	assert(transport::stats().slot[0].moves.combined == 1);
	auto &samples = transport::stats().slot[2].sample;
	assert(answers[0] && answers[1] && samples[1].fresh == 1 &&
	       samples[2].fresh == 1);
	assert(samples[0].attempts && samples[1].attempts > 1 &&
	       samples[2].attempts > 1);
	puts("Fresh replies on both alternate frequencies and home restoration passed");
	unsigned rescued = 0;
	for (auto hits : policy.retry.wins)
		rescued += hits;
	assert(rescued == 400 && policy.retry.large == 2);
	assert(!policy.retry.lateMask && policy.retry.early > 350 &&
	       policy.retry.maximum > 0);
	for (unsigned i = 1; i < 4; i++)
		assert(policy.retry.wins[i]);
	assert(counts[POLL_ASYNC] >= 5000 && !counts[0] && !counts[1] &&
	       !counts[2]);
	// Early alternate replies split one simulated fade below the burst threshold.
	assert(!failures && bursts == 3 && captures > 4400 - 101 &&
	       g_curSlot == 0);
	assert((pollEngineStatus() & 0x3f) == 39);
	// An unavailable PPI channel must neither inflate D's share nor
	// start a blocking poll. Resume when the resource is free.
	channels = 1u << 10;
	at(target - 1700);
	ms += 4;
	rfConnStep();
	assert(failures == 1 && counts[3] >= 5000 && !radioInFlight());
	assert(channels == (1u << 10) && (pollEngineStatus() & 8));
	channels = 0;
	ms += 33;
	at(target + 33000);
	expectedSlot = 0;
	rfConnStep();
	assert(radioInFlight() && g_curSlot == 0);
	at(timer.CC[0]);
	event(timer.EVENTS_COMPARE[0]);
	at(us + 92);
	end();
	at(us + 120);
	event(radio.EVENTS_ADDRESS);
	at(us + 170);
	radio.EVENTS_CRCOK = 1;
	end();
	modelPeer = (peers | probe) ? __builtin_ctz(peers | probe) : -1;
	rfAsyncService();
	clean();
	assert(counts[3] > 5001 && !counts[0] && !(pollEngineStatus() & 8));
	target = timer.CC[0] + 4000;
	// An incompatible diagnostic mode pauses D. A is manual.
	g_pollGet = true;
	at(target);
	rfConnStep();
	assert(!radioInFlight() && !counts[0]);
	g_pollGet = false;
	selection = POLL_CONTROL;
	pollEngineReset();
	at(target + 5000);
	rfConnStep();
	assert(counts[0] == 1);
	puts("Three saved pairings: 5001 D cycles, zero automatic A cycles");
}

static void testPeers()
{
	using namespace transport;
	selection = POLL_ASYNC;
	pollEngineReset();
	scheduler().rescue = true;
	g_slot[3].used = true;
	unsigned base = counts[3];
	uint32_t target = us + 5000;
	ms += 50;
	leaders.cursor = 0;
	memset(g_connReplyMs, 0, sizeof g_connReplyMs);
	g_connReplyMs[0] = ms;
	probedAt = ms;
	for (unsigned frame = 0; frame < 1160; frame++) {
		if (frame == 160)
			base = counts[3];
		ms += 4;
		uint8_t activeMask = 0;
		for (int i = 0; i < 4; i++)
			if (g_connReplyMs[i])
				activeMask |= 1u << i;
		at(target - (frame ? 1750 : 24));
		auto order = leaders;
		expectedSlot = order.pick(15, activeMask);
		modelPeer = -1;
		rfConnStep();
		assert(g_curSlot == expectedSlot && timer.CC[0] == target);
		unsigned mask = 0;
		while (radioInFlight()) {
			assert(!(mask & (1u << g_curSlot)));
			mask |= 1u << g_curSlot;
			assert(timer.CC[0] - target < 4000u);
			at(timer.CC[0]);
			event(timer.EVENTS_COMPARE[0]);
			at(us + 92);
			end();
			at(us + 120);
			event(radio.EVENTS_ADDRESS);
			at(us + 170);
			radio.EVENTS_CRCOK = 1;
			end();
			auto copy = peerOrder;
			auto maskNext = peers ? peers : probe;
			modelPeer = copy.pick(maskNext, maskNext);
			rfAsyncService();
		}
		assert((mask & activeMask) == activeMask);
		if (frame >= 160)
			assert(mask == 15);
		clean();
		target += 4000;
	}
	assert(counts[3] == base + 4000);
	channels = 1u << 10;
	for (unsigned i = 0; i < 3; i++) {
		ms += 600;
		at(us + 600000);
		rfConnStep();
		assert(!radioInFlight() && scheduler().tripped == (i == 2));
	}
	assert(scheduler().reason == 4);
	channels = 0;
	modelPeer = -1;
	scheduler().rescue = false;
	pollEngineReset();
	puts("Four active slots, 4000 on-time exchanges and preflight rescue passed");
}
