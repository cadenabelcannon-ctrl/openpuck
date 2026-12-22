// Exercise the production scanner and policy with a simulated radio.
#include "channel_policy.h"
#include "radio_memory.h"
RadioMemory radioMemory;
void radioStartSafety()
{
}
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace spectrum;
static constexpr int NSLOT = 4;
static bool g_slotPoweredOff[NSLOT];
static uint32_t g_connReplyMs[NSLOT];
static uint32_t us, ms;
static bool wedge, noReady, noSample, owned, space = true;
static uint8_t g_channelLock = 0, g_sessCh = 80, setting = 31, hops = 1;
static const int CFG_EXT_LINK5 = 5, CFG_EXT_HITCH_MOVES = 3;
static const unsigned LS_V6_LEN = 254;
static uint8_t g_lastSession[400];
static constexpr int RF_CHANNEL_POOR = 1, RF_CHANNEL_GOOD = 2;
static bool g_rfHost = true, g_connOn = true, g_rfChGroupActive,
	    g_ambientSurveyRunning, g_ambientSurveyManual;
static int g_qos = 1, g_rfChHandoffState;
static const int RF_CH_IDLE = 0, RADIO_STATE_STATE_Disabled = 0,
		 RADIO_SHORTS_READY_START_Msk = 1;
static uint32_t g_rfHopInputNeutralSinceMs[4], g_rfHopInputLastReportMs[4];
static const uint32_t RF_CHANNEL_HANDOFF_INPUT_REPORT_FRESH_MS = 60;
static Control policy;
static struct {
	uint32_t STATE, FREQUENCY, SHORTS, EVENTS_DISABLED, EVENTS_READY,
		TASKS_RXEN, EVENTS_RSSIEND, TASKS_RSSISTART, RSSISAMPLE,
		TASKS_RSSISTOP, TASKS_DISABLE, EVENTS_END;
} radio;
static auto *NRF_RADIO = &radio;
static uint32_t millis()
{
	return ms;
}
static uint32_t pollAsyncClock()
{
	++us;
	if (us % 1000 == 0)
		ms++;
	if (radio.TASKS_RXEN) {
		radio.TASKS_RXEN = 0;
		radio.STATE = 2;
		radio.EVENTS_READY = !noReady;
	}
	if (radio.TASKS_RSSISTART) {
		radio.TASKS_RSSISTART = 0;
		radio.EVENTS_RSSIEND = !noSample;
		radio.RSSISAMPLE = radio.FREQUENCY == 52 ? 92 : 75;
	}
	if (radio.TASKS_DISABLE) {
		radio.TASKS_DISABLE = 0;
		radio.STATE = 0;
	}
	return wedge ? 0 : us;
}
static void rfConfigIdle(uint8_t ch)
{
	assert(!owned);
	radio.FREQUENCY = ch;
}
static bool radioInFlight()
{
	return owned;
}
static bool pollSurveyClock()
{
	return true;
}
static bool pollAsyncSelected()
{
	return true;
}
static bool pollEngineRoom(uint32_t budget)
{
	assert(budget >= 2000);
	return space;
}
static int policyOwner(uint32_t)
{
	return 0;
}
static uint8_t cfgExtRead(int k)
{
	return k == 5 ? setting : hops;
}
static bool strictSwitchPolling()
{
	return true;
}
static void rfChannelHistoryEnsureLoaded()
{
}
static int rfChannelHistoryDesignation(unsigned)
{
	return 0;
}
static bool rfRecoveryTargetFailed(uint8_t)
{
	return false;
}
static bool rfChannelRecoveryCooldownActive(uint32_t)
{
	return false;
}
static bool rfJournalBuilderActive()
{
	return false;
}
static void rfChannelRetuneNoControllers(uint8_t ch, uint32_t)
{
	g_sessCh = ch;
}
#include "channel_manager.h"
#include "radio_scheduler.h"
static const int CFG_EXT_RESCUE = 6;
static bool armSurvey(uint8_t);
#include "scanner.inc"
static bool armSurvey(uint8_t ch)
{
	finishSurvey(ch, policyEnergy(ch), ms);
	return true;
}
static void scanTests()
{
	g_sessCh = g_channelLock = 74;
	policyStartup();
	startupStep(true);
	assert(!sweeping && !policy.scans && policy.startCh == 74 &&
	       g_sessCh == 74);
	g_sessCh = 80;
	g_channelLock = 0;
	policy = decltype(policy)();
	radio.FREQUENCY = 80;
	owned = true;
	assert(!policyEnergy(52));
	owned = false;
	noReady = true;
	assert(!policyEnergy(52));
	noReady = false;
	noSample = true;
	assert(!policyEnergy(52));
	noSample = false;
	wedge = noReady = true;
	assert(!policyEnergy(52));
	wedge = noReady = false;
	assert(radio.STATE == 0 && radio.FREQUENCY == 80 && radio.SHORTS == 0);
	policyStartup();
	for (int sample = 0; sample < 120; sample++) {
		startupStep(true);
		ms += 13;
	}
	assert(policyStarted && policy.bootSweeps == 3 && policy.scans == 117 &&
	       g_sessCh == 52);
	ms = 4000;
	policy.observe(0, 52, ms, true, false);
	space = false;
	policyBackground();
	assert(policy.scans == 117);
	space = true;
	g_rfChGroupActive = true;
	policyBackground();
	assert(policy.scans == 117);
	g_rfChGroupActive = false;
	policyBackground();
	assert(policy.scans == 118);
	ms += 100;
	policyBackground();
	assert(policy.scans == 118);
	assert(!policyTarget(ms));
	uint8_t out[reportSize];
	policy.retry.gated = 0x30201;
	policy.retry.early = 9;
	policy.retry.large = 276;
	policy.retry.lateMask = 5;
	policy.retry.maximum = 75;
	link5Report(out);
	assert(out[98] == 1 && out[99] == 2 && out[100] == 3 && out[101] == 9 &&
	       out[104] == 20 && out[105] == 1 && out[106] == 0xc5 &&
	       out[107] == 75);
	resetRetryCounts();
	assert(!policy.retry.gated && !policy.retry.large &&
	       policy.retry.lateMask == 5);
	assert(out[0] == 1 && out[1] == 63 && out[2] == 52 && out[4] == 3 &&
	       out[16] == 118);
	for (int j = 0; j < 64; j++) {
		policy = Control();
		setting = j & 31;
		hops = j >> 5;
		g_sessCh = 80;
		policyStartup();
		for (int sample = 0; sample < 120; sample++) {
			startupStep(true);
			ms += 13;
		}
		assert(policy.flags == j &&
		       policy.scans == ((j & Startup) ? 117u : 0u));
		assert(g_sessCh == (((j & Startup) && (j & Moves)) ? 52 : 80));
	}
	policy = Control();
	setting = Memory;
	hops = 0;
	g_sessCh = 80;
	g_lastSession[0] = 7;
	g_lastSession[LS_V6_LEN + 3] = 42;
	policyStartup();
	for (int sample = 0; sample < 120; sample++) {
		startupStep(true);
		ms += 13;
	}
	assert(g_sessCh == 42);
	policy = Control();
	setting = 0;
	g_sessCh = 80;
	policyStartup();
	for (int sample = 0; sample < 120; sample++) {
		startupStep(true);
		ms += 13;
	}
	assert(g_sessCh == 80);
	policy = Control();
	setting = Startup | Background;
	noReady = true;
	policyStartup();
	for (int sample = 0; sample < 120; sample++) {
		startupStep(true);
		ms += 13;
	}
	assert(policy.skips == 3 && policy.scans == 0 && !policy.bootSweeps);
	noReady = false;
	policy.observe(0, 80, ms, true, false);
	policyBackground();
	assert(policy.scans == 0);
	puts("All 64 option combinations, cold scans, clock fault, DMA exclusion and memory passed");
}
static void policyTest(uint32_t start)
{
	Control c;
	c.flags = 63;
	auto air = [&](uint8_t ch, uint8_t db) {
		for (int k = 0; k < 8; k++)
			c.air[index(ch)].add(db, start);
	};
	assert(!c.candidate(80, start, 0, 0));
	air(80, 76);
	air(18, 81);
	assert(!c.candidate(80, start, 0, 0));
	air(52, 82);
	assert(c.candidate(80, start, 0, 0) == 52);
	assert(!c.candidate(80, start, 1u << index(52), 0));
	assert(!c.candidate(80, start + 45001, 0, 0));
	for (unsigned i = 0; i <= 3000; i++) {
		bool miss = i >= 1000 && i < 2500 && i % 500 < 12;
		c.observe(0, 80, start + 4 * i, !miss,
			  i >= 1000 && i < 2500 && i % 500 == 12);
	}
	uint32_t now = start + 12000;
	assert(!c.decide(now, 0, 0, false));
	assert(c.decide(now, 0, 0, true) == 52);
	c.request(52, now);
	assert(!c.decide(now, 0, 0, true));
	Control failed = c;
	failed.settle(80, now);
	assert(failed.failures == 1 && !failed.candidate(80, now, 0, 0));
	c.settle(52, now);
	assert(c.trial && !c.wanted);
	Control better = c;
	for (unsigned i = 1; i <= 1600; i++) {
		c.observe(0, 52, now + 4 * i, i % 3 != 1, false);
		better.observe(0, 52, now + 4 * i, true, false);
	}
	now += 6400;
	assert(!better.decide(now, 0, 0, true));
	assert(!c.decide(now, 0, 0, false) && c.returnDue);
	assert(c.decide(now, 0, 0, true) == 80);
	c.request(80, now);
	c.settle(80, now);
	assert(c.returns == 1 && c.moved == 2 && !c.trial);
	assert(!c.candidate(80, now, 0, 0));
	for (unsigned i = 1; i <= 15500; i++)
		c.observe(0, 80, now + 4 * i, true, false);
	assert(c.preference(now + 62000) == 80);
	c.flags = 0;
	assert(!c.preference(now + 62000));
}
static void retryTests()
{
	Retry r;
	unsigned arms[4] = {};
	for (unsigned i = 0; i < 10000; i++) {
		auto d = r.next(4000 * i);
		assert(d && d <= 1500 && d % 500 == 0);
		arms[d / 500]++;
	}
	assert(arms[1] > 2000 && arms[2] > 4500 && arms[3] > 2000);
	for (int i = 0; i < 8; i++) {
		assert(!r.narrow(0));
		r.sample(0, false, false, true, 342, 13);
	}
	for (int i = 0; i < 16; i++)
		assert(r.narrow(0));
	assert(!r.narrow(0) && r.narrow(0));
	r.sample(0, false, false, true, 300, 1);
	assert(!r.narrow(0) && r.lateMask == 1);
	r.sample(1, false, false, false, 500, 1);
	assert(r.lateMask == 1 && r.maximum == 75);
	r.sample(1, false, false, true, 0, 1);
	assert(r.lateMask == 3);
	puts("Guarded address cutoff and retry bins passed");
}
#include "radio_telemetry.h"
static uint32_t g_rfHopInputReportSeq[4], g_lastSessBeacon, g_lastChannelHopMs,
	g_qosLastHopMs;
static uint8_t g_recoveryTargetChannel, g_statsCh, g_channelPolicyPending,
	liveMask = 1;
static const int LS_CAUSE_OTHER = 0;
static const int LS_CAUSE_HITCH = 1;
static uint8_t rfChannelLiveMask(uint32_t)
{
	return liveMask;
}
static int rfChannelMaskSlot(uint8_t)
{
	return 0;
}
static void rfChannelHistorySyncResidence()
{
}
static void rfLinkQualityResetWindow(uint8_t)
{
}
static void rfChannelRecoverySyncResidence()
{
}
static void rfChannelGroupAbort()
{
	g_rfChGroupActive = false;
}
static uint8_t g_rfChHandoffOld, g_rfChHandoffTarget;
static uint32_t g_rfChHandoffStartedMs;
static bool rfChannelGroupBegin(uint8_t from, uint8_t to, uint8_t, uint32_t now,
				bool)
{
	g_rfChHandoffOld = from;
	g_rfChHandoffTarget = to;
	g_rfChHandoffStartedMs = now;
	return g_rfChGroupActive = true;
}
static void linkStatsHandoff(uint8_t)
{
}
static void linkStatsLogMove(uint8_t, uint8_t, int, bool, uint32_t)
{
}
#include "rf_scored_move.h"

static void migrationTest()
{
	auto &e = adaptive::engine();
	e = adaptive::Engine();
	policy = Control();
	policy.flags = Moves;
	g_sessCh = 74;
	auto &line = transport::stats().slot[0];
	const uint8_t v1[] = { 0xf3, 1 };
	line.connected(74, true);
	line.announced();
	line.protocol(v1, 2);
	line.started(50);
	line.response(true);
	e.sample(74, 85);
	e.sample(8, 98);
	e.sample(16, 92);
	e.result(0, 74, true, true, true, 100);
	g_channelLock = 74;
	assert(!scoredStart(100));
	g_channelLock = 0;
	liveMask = 3;
	assert(!scoredStart(100));
	liveMask = 1;
	owned = true;
	assert(!scoredStart(100));
	owned = false;
	assert(line.ready);
	assert(scoredStart(100) && g_rfChGroupActive);
	assert(!line.ready);
	// Input bundled with the E4 ACK predates verification.
	++g_rfHopInputReportSeq[0];
	scoredProgress(104, true);
	assert(g_sessCh == 8 && !policy.moved);
	line.connected(8, false);
	scoredProgress(106);
	assert(!line.ready && !policy.moved);
	++g_rfHopInputReportSeq[0];
	scoredProgress(108);
	assert(policy.moved == 1 && !g_rfChGroupActive && g_sessCh == 8);
	assert(line.ready && !line.due(108));
	assert(line.maps == 1 && line.confirmed == 1);
	for (unsigned i = 0; i < 3; i++)
		e.result(0, 8, true, true, false, 6000 + i * 4);
	assert(scoredStart(6008));
	scoredProgress(6012, true);
	scoredProgress(6112);
	assert(e.move.phase == adaptive::Move::Reverse);
	scoredProgress(6116, true);
	auto &m = transport::stats().slot[0].moves;
	assert(m.backup == 1 && m.burst == 1 && m.ack == 2 && m.verified == 1 &&
	       m.reversed == 1 && m.restored == 1);
	assert(g_sessCh == 8 && !g_rfChGroupActive && policy.failures == 1);
	assert(e.hunt.active() && !line.ready);
	e.hunt.observe(0, 8, true);
	scoredStart(6120);
	assert(!e.hunt.active() && m.foundOld == 1);
	assert(!line.ready && !line.versionSent && line.due(6120));
	e.result(0, 8, true, true, true, 12000);
	assert(scoredStart(12000));
	uint8_t target = e.move.to;
	scoredProgress(12510);
	scoredProgress(13020);
	assert(!g_rfChGroupActive && e.hunt.matches(0, 8));
	e.hunt.observe(0, 2, true);
	e.hunt.observe(0, 80, true);
	e.hunt.observe(1, target, true);
	e.hunt.observe(0, target, false);
	scoredStart(13024);
	assert(!e.hunt.found && g_sessCh == 8);
	e.hunt.observe(0, target, true);
	scoredStart(13028);
	assert(!e.hunt.active() && g_sessCh == target && m.foundNew == 1);
	assert(!line.ready && line.home == target && line.due(13028));
	e.hunt.begin(0, target, 8);
	liveMask = 3;
	scoredStart(13032);
	assert(!e.hunt.active());
}
int main()
{
	scanTests();
	policyTest(0);
	policyTest(0xfffff000u);
	retryTests();
	migrationTest();
	puts("Link5 measurements, stale-data rejection, trial, return, memory and clock wrap passed");
}
