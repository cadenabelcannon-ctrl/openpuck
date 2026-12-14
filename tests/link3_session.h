// The production dispatch and completion functions run on the register
// model. Stub unrelated UI, telemetry, decoder and legacy radio entry points.
static const int NSLOT = 4, MODE_SW_PRO = 4, RF_CH_IDLE = 0;
static const int RADIO_MODE_MODE_Ble_2Mbit = 4, RELAY_FRAME_SIZE = 48;
static int g_usbMode = MODE_SW_PRO, g_curSlot = -1;
static bool g_slotPoweredOff[4], g_e7announce, g_pollGet, g_rfHost = true;
static bool g_ambientSurveyRunning, g_ambientSurveyManual, g_rfChGroupActive;
static uint8_t g_sessCh = 52, g_connSt, g_connStep, g_e7b, g_getParam,
	       g_pollPid[4];
static uint32_t g_stF1[4], g_stRelay[4], g_connReplyMs[4], g_stPoll[4],
	g_connPoll;
static uint32_t g_rfHopInputReportSeq[4], g_lastPollUs, g_lastSessBeacon;
static uint32_t g_pollDtCnt, g_pollDtSum, g_chF1[1], g_rxWin = 1200;
static int g_rfChHandoffState, g_e3mode = 1, g_mode = 4, g_crccnf = 2;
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
static void hitchNotePoll(int, bool, bool, uint32_t)
{
}
static void link4Attempt(uint8_t, uint8_t, bool, bool, bool, bool, uint32_t)
{
}
static void link3Fault(int)
{
	++failures;
}
static void link3Launch(int, uint32_t)
{
}
static void switchProCapture(int, uint32_t)
{
	++captures;
}
static void rfLinkQualityNotePoll(int, bool)
{
}
static bool rfJournalBuilderActive()
{
	return false;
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
static uint8_t rfTakeRelay(uint8_t *, bool)
{
	return 0;
}
static uint8_t rfConnTx(int, int, uint8_t *, int, int = 0)
{
	assert(selection == POLL_CONTROL);
	return 1;
}
static uint8_t enginePoll(int, int, int, bool)
{
	assert(false);
	return 0;
}
static uint8_t rfDecodeReply(int k, int, int, bool got, bool ok)
{
	if (!got || !ok)
		return 0;
	g_connReplyMs[k] = ms;
	++g_stF1[k];
	++g_rfHopInputReportSeq[k];
	return 46;
}
#include "link5.h"
static link5::Control l5;
#include "dispatch.inc"

static void testSwitchSession()
{
	pollEngineReset();
	ms = 5000;
	at(5000000);
	g_slot[0].used = g_slot[1].used = g_slot[2].used = true;
	rfConnStep();
	uint32_t target = us + 24;
	for (int n = 0; n < 5000; n++) {
		// Start on controller 3. Inject three short fades, then a
		// two-second loss. Only controller 1 answers after the loss.
		ms = 5000 + n * 4;
		if (n == 1800)
			l5.flags = link5::Timing;
		at(n ? target - 1750 : target - 24);
		// After 250 silent periods (1 s) scanning resumes.
		expectedSlot = n < 2	 ? n :
			       n < 1249	 ? 2 :
			       n <= 1502 ? (n - 1249 + 2) % 3 :
					   0;
		rfConnStep();
		assert(rfAsyncBusy() && g_curSlot == expectedSlot);
		bool good = n >= 2 && !(n >= 1000 && n < 1500) &&
			    !(n >= 200 && n < 350 && n % 50 < 12) &&
			    (n < 1500 || g_curSlot == 0);
		assert(timer.CC[0] == target);
		unsigned attempts = 0;
		while (rfAsyncBusy()) {
			assert(++attempts <= 2);
			if (attempts == 2) {
				assert(timer.CC[0] ==
				       us + 24 +
					       (n < 1800 ? cycle3.spread() :
							   cycle3.retryOffset));
				assert(timer.CC[2] - target < 4000);
			}
			at(timer.CC[0]);
			event(timer.EVENTS_COMPARE[0]);
			at(us + 92);
			end();
			if (good &&
			    !(n >= 1800 && n % 8 == 0 && attempts == 1)) {
				at(us + 290);
				radio.EVENTS_CRCOK = 1;
				end();
			} else {
				at(timer.CC[2]);
				event(timer.EVENTS_COMPARE[2]);
				event(radio.EVENTS_DISABLED);
			}
			rfAsyncService();
		}
		clean();
		target += 4000;
	}
	unsigned rescued = 0;
	for (auto hits : l5.retry.wins)
		rescued += hits;
	assert(rescued == 400);
	assert(counts[POLL_ASYNC] == 5000 && !counts[0] && !counts[1] &&
	       !counts[2]);
	assert(!failures && bursts == 4 && captures > 4400 && g_curSlot == 0);
	assert((pollEngineStatus() & 0x3f) == 39);
	// An unavailable PPI channel must neither inflate D's share nor
	// start a blocking poll. Resume when the resource is free.
	channels = 1u << 10;
	at(target - 1700);
	ms += 4;
	rfConnStep();
	assert(failures == 1 && counts[3] == 5000 && !rfAsyncBusy());
	assert(channels == (1u << 10) && (pollEngineStatus() & 8));
	channels = 0;
	ms += 33;
	at(target + 33000);
	expectedSlot = 0;
	rfConnStep();
	assert(rfAsyncBusy() && g_curSlot == 0);
	at(timer.CC[0]);
	event(timer.EVENTS_COMPARE[0]);
	at(us + 92);
	end();
	at(us + 290);
	radio.EVENTS_CRCOK = 1;
	end();
	rfAsyncService();
	clean();
	assert(counts[3] == 5001 && !counts[0] && !(pollEngineStatus() & 8));
	target = timer.CC[0] + 4000;
	// An incompatible diagnostic mode pauses D. A is manual.
	g_pollGet = true;
	at(target);
	rfConnStep();
	assert(!rfAsyncBusy() && !counts[0]);
	g_pollGet = false;
	selection = POLL_CONTROL;
	pollEngineReset();
	at(target + 5000);
	rfConnStep();
	assert(counts[0] == 1);
	puts("Three saved pairings: 5001 D cycles, zero automatic A cycles");
}
