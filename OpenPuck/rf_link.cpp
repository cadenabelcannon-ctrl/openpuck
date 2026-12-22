#include "rf_link.h"
#include "rf_journal_layout.h"
#include "radio.h"
#include "radio_memory.h"
#include "poll_engine.h"
#include "radio_scheduler.h"
#include "channel_manager.h"
#include "stream_output.h"
#include "bonds.h"
#include "config.h"
#include "triton.h"
#include "haptics.h"
#include "steam_commands.h"
#include "puck_hid.h" // g_cmdCapture (suppress I45 during feature-command capture)
#include "controllers.h"
#include "status_led.h"
#include "fault_diag.h"
#include "usb_mount.h" // modeSwitchReboot()
#include "paddle_profiles.h" // paddleProfilesOnInput()

#include "link_stats.h"
#include "input_idle.h" // inputIdleNote()
#include "pad_dpad.h" // padDpadApply()
#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <string.h>

bool g_rfHost = true;
bool g_connOn = true;
uint8_t g_connType = 0xE7; // start with protocol-version handshake, then 0xE3
// 0=current(slow/awake), 1=protocol-version-1. 'V<n>' to toggle.
uint8_t g_e7b = 0;
uint8_t g_connLen = 0x08;
// GET report 0x45 param byte. 'q' cmd.
uint8_t g_getParam = 0x00;
// cycling the ESB PID drains the controller's report queue (~400 new/s vs ~60 with a fixed PID). 'e<n>' selects.
uint8_t g_e3mode = 1;

// ---- real-puck alignment (sniff1.json: a bonded controller RECONNECTING) ----
// The live air capture of a real puck<->controller reconnect shows the controller streams 0xF1 input in
// response to a BARE 0xE3 poll (1-byte payload, just the opcode) with NO 0xE7 awake-announce and NO
// GET-report-0x45 sub-TLV -- 1857 of the puck's 2003 polls were bare E3, and the very first session frame
// (a bare E3) was answered by F1 immediately. That contradicts the earlier RE "recipe" (rf_link.h) which
// assumed E7 + GET-0x45 were required. So these now default to the real-puck behavior; flip them at runtime
// ('d'/'n' console cmds) to fall back to the legacy GET/E7 path for an A/B comparison on hardware.
bool g_pollGet =
	false; // false = bare E3 poll (real puck); true = append GET-report-0x45 TLV (legacy)
bool g_e7announce =
	false; // false = no E7 awake-announce (real puck); true = announce host-awake (legacy)
// Session-channel E1 host-frame keepalive. The real puck sends NO E1 on its session channel (the bonded
// controller already knows the per-bond address and just resumes). OpenPuck still needs E1 because it runs
// the SHARED "ibex" address, not the (un-reversed) per-bond address -- E1 is how the controller learns this
// puck's session base/prefix/channel. So this defaults ON; turn it off ('m') to test the real-puck "no
// session E1" model once per-bond addressing exists. Discovery on ch2 is separate and always runs.
bool g_e1keepalive = true;

bool g_connVerbose = false;
// poll RX-window (us): the poll BUSY-WAITS up to this long for the controller's reply. The reply returns
// EARLY (EVENTS_END) on a successful poll, so this window is only paid IN FULL on a genuine no-reply --
// one slot needs (g_rxWin + overhead) < g_pollUs(4000) so a no-reply poll still fits inside the 250 Hz
// cycle. 1200 is the proven value; it was briefly raised to 2000 (issue-72, delayed-reply tolerance) which
// dropped the rate. FIXED + not configurable (like g_pollUs): there is no good reason to raise it in the
// field, and doing so silently starves the poll cycle. Any persisted/old value is ignored.
const uint32_t g_rxWin = 1200;
unsigned long g_connCooldown = 0;

uint8_t g_connSt = 0; // 0=announce awake, 1=poll loop
uint8_t g_connStep = 0; // repeat counter within a state
uint16_t g_connPoll = 0; // poll counter (re-assert awake every 32nd)
uint32_t g_connF1 = 0;
uint8_t g_connF3v = 0xFF;

uint8_t g_qos = 1;
uint8_t g_hopIdx = 0;
volatile uint16_t g_qosBad = 0;
unsigned long g_qosCheckMs = 0, g_qosLastHopMs = 0;

// clean, spread channels (from the puck's RSSI/PER scan)
unsigned long g_linkQualityCheckMs = 0, g_lastChannelHopMs = 0;

#define RF_LINK_QUALITY_WINDOW_MS 1000u
#define RF_LINK_QUALITY_MIN_POLLS 150u
// Three valid windows below this success threshold can request one recovery
// attempt after the minimum channel residence.
#define RF_LINK_QUALITY_BAD_SUCCESS_PERMILLE 550u
#define RF_LINK_QUALITY_BAD_STREAK_WINDOWS 3u
#define RF_LINK_QUALITY_MIN_RESIDENCY_MS 10000u
#define RF_CHANNEL_RECOVERY_RETRY_COOLDOWN_MS 30000u
static uint32_t g_linkQualityPolls[NSLOT] = {};
static uint32_t g_linkQualityReplies[NSLOT] = {};
static uint8_t g_linkQualityBadStreak[NSLOT] = {};

// Recovery target state is session-only and explicit. Zero means disarmed.
static uint8_t g_recoveryTargetChannel = 0;
static uint8_t g_recoveryResidenceChannel = 0;
static bool g_recoveryRequestedThisResidence = false;
static unsigned long g_recoveryCooldownUntilMs = 0;
static uint64_t g_recoveryFailedTargetMask = 0;
static uint8_t g_recoveryLastFailedTarget = 0;

#define RF_RECOVERY_CHANNEL_MIN 4u
#define RF_RECOVERY_CHANNEL_MAX 80u
#define RF_RECOVERY_CHANNEL_COUNT 39u
#define RF_CHANNEL_EVIDENCE_WINDOWS 5u
#define RF_CHANNEL_EVIDENCE_MIN_SUCCESS_PERMILLE 800u
#define RF_CHANNEL_EVIDENCE_MAX_AGE_MS 120000u
#define RF_CHANNEL_RECOVERY_MIN_IMPROVEMENT_PERMILLE 200u

// Recovery evidence is per participant and target authority is cohort-wide.
// The same selector is authoritative for cohorts of one through four participants.
static uint8_t g_channelEvidenceGoodCount[NSLOT][RF_RECOVERY_CHANNEL_COUNT] = {};
static uint32_t g_channelEvidenceGoodSum[NSLOT][RF_RECOVERY_CHANNEL_COUNT] = {};
static uint16_t g_channelEvidenceMean[NSLOT][RF_RECOVERY_CHANNEL_COUNT] = {};
static uint32_t g_channelEvidenceLastGoodMs[NSLOT]
					   [RF_RECOVERY_CHANNEL_COUNT] = {};
static uint8_t g_channelEvidenceParticipantMask = 0;
static uint8_t g_channelEvidenceResidenceChannel = 0;
static bool g_channelRecoveryDecidedThisResidence = false;

// Progressive exploration: no full-band outage scan. One channel is learned
// naturally whenever degradation already requires a migration.
#define RF_CHANNEL_HISTORY_POOL_COUNT 14u
#define RF_CHANNEL_HISTORY_GOOD_WINDOWS 5u
#define RF_CHANNEL_HISTORY_GOOD_PERMILLE 800u
#define RF_CHANNEL_HISTORY_BAD_PERMILLE 550u
#define RF_CHANNEL_HISTORY_BAD_WINDOWS 3u
#define RF_CHANNEL_HISTORY_PERSIST_MAX_WRITES_PER_BOOT 4u
#define RF_CHANNEL_HISTORY_PERSIST_MIN_INTERVAL_MS 30000u
#define RF_CHANNEL_JOURNAL_FORMAT 2u
#define RF_CHANNEL_JOURNAL_WORD_INTERVAL_US 8000u
#define RF_CHANNEL_JOURNAL_LIVE_WORD_MAX_US 250u
#define RF_CHANNEL_JOURNAL_TIMER3_TICKS_PER_US 16u
#define RF_CHANNEL_JOURNAL_OFFLINE_GUARD_MS 1000u
#define RF_CHANNEL_JOURNAL_MAGIC 0x51323735u
#define RF_CHANNEL_JOURNAL_COMMIT 0x51323743u
static_assert(RF_CHANNEL_HISTORY_POOL_COUNT == spectrum::bands,
	      "RF channel list");
static const auto &g_recoveryChannelPool = spectrum::pool;
static spectrum::Control policy;
static bool scheduledPolling();
static PollCycle exchange;
static bool armSurvey(uint8_t ch);
static void finishAuxiliary(const ExchangeResult &r);

// Persistent priors are loaded from the channel-history journal. Runtime evidence
// always overrides these priors for operational target selection.
static uint8_t
	g_channelHistoryPersistentWorstPct[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t
	g_channelHistoryPersistentMeanPct[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t
	g_channelHistoryPersistentConfidence[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t
	g_channelHistoryPersistentTrials[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t
	g_channelHistoryPersistentPenalty[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t
	g_channelHistoryPersistentRecentOrder[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t g_channelHistoryPersistentOrderCounter = 0;
static bool g_channelHistoryPersistentLoaded = false;
static bool g_channelHistoryPersistentDirty = false;
static uint32_t g_channelHistoryPersistentGeneration = 0;
static uint8_t g_channelHistoryPersistentWrites = 0;
static unsigned long g_channelHistoryPersistentLastWriteMs = 0;

// Ambient RSSI is diagnostic and can only rank channels that have never been
// tried. Real packet-delivery evidence and learned journal history remain
// authoritative for every explored channel.
#define RF_AMBIENT_SURVEY_PASSES 3u
#define RF_AMBIENT_SURVEY_SAMPLE_US 1200u
#define RF_AMBIENT_SURVEY_STEP_MS 100u
#define RF_AMBIENT_SURVEY_IDLE_GUARD_MS 10000u
#define RF_AMBIENT_SURVEY_POST_HOP_GUARD_MS 30000u
#define RF_AMBIENT_SURVEY_REFRESH_MS 60000u
#define RF_AMBIENT_SURVEY_SAMPLE_RETRY_MAX 5u
static uint8_t g_ambientStableRssi[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t g_ambientWorkRssi[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t g_ambientWorkSamples[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static bool g_ambientStableValid = false;
static bool g_ambientSurveyRunning = false;
static bool g_ambientSurveyPending = false;
// An explicit WebUSB survey may borrow the radio while a controller is live.
static bool g_ambientSurveyManual = false;
static uint8_t g_ambientSurveyIndex = 0;
static uint8_t g_ambientSurveyPass = 0;
static uint8_t g_ambientSurveyChannel = 0;
static uint16_t g_ambientSurveyGeneration = 0;
static unsigned long g_ambientSurveyIdleSinceMs = 0;
static unsigned long g_ambientSurveyLastStepMs = 0;
static unsigned long g_ambientSurveyLastCompleteMs = 0;
static unsigned long g_ambientSurveyLastAttemptMs = 0;
static uint8_t g_ambientSurveySampleRetry = 0;
static uint8_t g_ambientSurveyFailure = RF_AMBIENT_SURVEY_FAIL_NONE;
static uint8_t g_ambientSurveyFailureChannel = 0;

#define RF_JOURNAL_BUILDER_WINDOWS 60u
#define RF_JOURNAL_BUILDER_SETTLE_MS 2000u
#define RF_JOURNAL_BUILDER_BETWEEN_MS 400u
#define RF_JOURNAL_BUILDER_RECONNECT_STABLE_MS 1000u
#define RF_JOURNAL_BUILDER_HOP_ATTEMPTS 2u

enum RfJournalBuilderFailure : uint8_t {
	RF_JOURNAL_BUILDER_FAIL_NONE = 0,
	RF_JOURNAL_BUILDER_FAIL_NO_CONTROLLERS = 1,
	RF_JOURNAL_BUILDER_FAIL_BUSY = 2,
	RF_JOURNAL_BUILDER_FAIL_JOURNAL_FULL = 3,
	RF_JOURNAL_BUILDER_FAIL_NO_VALID_CHANNEL = 4,
	RF_JOURNAL_BUILDER_FAIL_FINAL_HOP = 5,
	RF_JOURNAL_BUILDER_FAIL_SAVE = 6,
	RF_JOURNAL_BUILDER_FAIL_JOURNAL_WRITE_BUSY = 7,
	RF_JOURNAL_BUILDER_FAIL_IDLE_TIMEOUT_QUERY = 8,
	RF_JOURNAL_BUILDER_FAIL_STARTUP_SAVE = 9,
	RF_JOURNAL_BUILDER_FAIL_AMBIENT_SURVEY = 10,
};

static uint8_t g_rfJournalBuilderPhase = RF_JOURNAL_BUILDER_IDLE;
static uint8_t g_rfJournalBuilderResumePhase = RF_JOURNAL_BUILDER_IDLE;
static uint8_t g_rfJournalBuilderParticipants = 0;
static uint8_t g_rfJournalBuilderOriginChannel = 0;
static uint8_t g_rfJournalBuilderIndex = 0;
static uint8_t g_rfJournalBuilderChannel = 0;
static uint8_t g_rfJournalBuilderBestChannel = 0;
static uint8_t g_rfJournalBuilderFailure = RF_JOURNAL_BUILDER_FAIL_NONE;
static uint8_t g_rfJournalBuilderHopAttempts = 0;
static uint16_t g_rfJournalBuilderSurveyGeneration = 0;
static unsigned long g_rfJournalBuilderPhaseMs = 0;
static unsigned long g_rfJournalBuilderCohortStableMs = 0;
static bool g_rfJournalBuilderCancelRequested = false;
static bool g_rfJournalBuilderPromoted = false;
static uint16_t
	g_rfJournalBuilderWorstPermille[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint32_t
	g_rfJournalBuilderMeanSumPermille[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t
	g_rfJournalBuilderValidWindows[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t g_rfJournalBuilderBadWindows[RF_CHANNEL_HISTORY_POOL_COUNT] = {};

// Builder keep-awake is crash-tolerant: read each frozen participant's live
// inactivity timeout, then pulse that controller by one second and immediately
// restore the exact captured value. Hardware proved that a same-value write does
// not reset inactivity, while this +1 -> original transition does. No long-lived
// timeout override exists for Complete/Cancel/Failure to clean up.
#define RF_JOURNAL_BUILDER_IDLE_SETTING 50u
#define RF_JOURNAL_BUILDER_IDLE_WRITE_REPS 3u
#define RF_JOURNAL_BUILDER_IDLE_QUERY_RETRY_MS 500u
#define RF_JOURNAL_BUILDER_IDLE_QUERY_TIMEOUT_MS 5000u
#define RF_JOURNAL_BUILDER_IDLE_PULSE_INTERVAL_MS 60000u
static uint8_t g_rfJournalBuilderIdleValueValidMask = 0;
static uint16_t g_rfJournalBuilderIdleValueSeconds[NSLOT] = {};
static unsigned long g_rfJournalBuilderIdleQueryStartedMs = 0;
static unsigned long g_rfJournalBuilderIdleLastQueryMs[NSLOT] = {};
static unsigned long g_rfJournalBuilderIdleLastPulseMs = 0;
static bool g_rfJournalBuilderSurveyStarted = false;

static void rfLinkQualityResetWindow(int slot);
static void rfChannelEvidenceSyncResidence();
static bool rfRecoveryTargetFailed(uint8_t ch);
static bool rfChannelRecoveryCooldownActive(unsigned long now);
static void rfChannelRecoveryAbandonAutomaticAttempt(uint8_t target,
						     unsigned long now);
static void rfChannelGroupAbort();
static void rfAmbientSurveyAbort();
static bool rfChannelGroupBegin(uint8_t oldCh, uint8_t newCh, uint8_t mask,
				unsigned long now, bool manualImmediate);

static bool rfJournalBuilderActive()
{
	return g_rfJournalBuilderPhase >= RF_JOURNAL_BUILDER_SURVEY &&
	       g_rfJournalBuilderPhase <= RF_JOURNAL_BUILDER_PAUSED;
}

static uint8_t rfChannelLiveMask(unsigned long now);
static void rfJournalBuilderResetQualityWindows()
{
	for (int s = 0; s < NSLOT; s++) {
		rfLinkQualityResetWindow(s);
		g_linkQualityBadStreak[s] = 0;
	}
	g_linkQualityCheckMs = millis();
	g_qosCheckMs = g_linkQualityCheckMs;
}

// The journal occupies a fixed flash window outside the linked application
// image. The WebUSB updater caps normal images below this address and stages
// incoming data above the journal, so neither update path aliases learned RF
// history. If a future build grows into the reserved window, persistence fails
// closed instead of writing over live firmware.
extern "C" {
extern uint32_t __etext[];
extern uint32_t __data_start__[];
extern uint32_t __data_end__[];
}
static uintptr_t rfChannelJournalFlashUsedEnd()
{
	return (uintptr_t)__etext +
	       ((uintptr_t)__data_end__ - (uintptr_t)__data_start__);
}

// This NOBITS section reserves the fixed journal window in the linker address
// map without emitting bytes into HEX/UF2. The Makefile pins this section to
// RF_CHANNEL_JOURNAL_BASE; if linked application data grows into the window,
// GNU ld rejects the overlap before a firmware artifact can be produced. The
// exported symbol is referenced by rfChannelJournalBase(), so --gc-sections
// cannot discard the reservation as an otherwise-unreferenced input section.
extern "C" uint8_t g_rfChannelJournalGuard[];
__asm__(".section .rf_journal_guard,\"a\",%nobits\n"
	".global g_rfChannelJournalGuard\n"
	"g_rfChannelJournalGuard:\n"
	".space 8192\n"
	".previous\n");

struct RfChannelJournalRecord {
	uint32_t magic;
	uint32_t sequence;
	uint8_t format;
	uint8_t poolCount;
	uint8_t orderCounter;
	uint8_t reserved;
	uint8_t worstPct[RF_CHANNEL_HISTORY_POOL_COUNT];
	uint8_t meanPct[RF_CHANNEL_HISTORY_POOL_COUNT];
	uint8_t confidence[RF_CHANNEL_HISTORY_POOL_COUNT];
	uint8_t trials[RF_CHANNEL_HISTORY_POOL_COUNT];
	uint8_t penalty[RF_CHANNEL_HISTORY_POOL_COUNT];
	uint8_t recentOrder[RF_CHANNEL_HISTORY_POOL_COUNT];
	uint32_t crc32;
	uint32_t commit;
};
static_assert(sizeof(RfChannelJournalRecord) == 104u,
	      "channel journal record layout changed");
#define RF_CHANNEL_JOURNAL_RECORDS_PER_PAGE \
	(RF_CHANNEL_JOURNAL_PAGE_BYTES / sizeof(RfChannelJournalRecord))
#define RF_CHANNEL_JOURNAL_TOTAL_RECORDS \
	(RF_CHANNEL_JOURNAL_RECORDS_PER_PAGE * RF_CHANNEL_JOURNAL_PAGE_COUNT)

static uint32_t g_channelJournalSequence = 0;
static int16_t g_channelJournalLatestSlot = -1;
static int16_t g_channelJournalFreeSlot = -1;
static RfChannelJournalRecord g_channelJournalJob = {};
static int16_t g_channelJournalJobSlot = -1;
static uint8_t g_channelJournalJobWord = 0;
static bool g_channelJournalJobActive = false;
static uint32_t g_channelJournalJobGeneration = 0;
static uint32_t g_channelJournalLastWordUs = 0;
static uint32_t g_channelJournalNoLiveSinceMs = 0;
static bool g_channelJournalSoftDeviceChecked = false;
static bool g_channelJournalSoftDeviceEnabled = false;
static bool g_channelJournalLiveWriteUnsafe = false;

// Current-boot evidence. A historical score is a prior, never current proof.
static uint8_t
	g_channelHistoryRuntimeGoodStreak[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t
	g_channelHistoryRuntimeBadStreak[RF_CHANNEL_HISTORY_POOL_COUNT] = {};
static uint8_t g_channelHistoryResidenceChannel = 0xFFu;
static bool g_channelHistoryResidenceOutcomeRecorded = false;

#define RF_STARTUP_CHANNEL_READY_WINDOWS 5u
#define RF_STARTUP_CHANNEL_SETTLE_WINDOWS 2u
#define RF_STARTUP_CHANNEL_GOOD_SUCCESS_PERMILLE 800u

struct RfStartupChannelObservation {
	bool active;
	bool settledGood;
	uint8_t channel;
	uint8_t validWindows;
	uint8_t priorGoodChannel;
};

static bool g_startupWasUp[NSLOT] = {};
static RfStartupChannelObservation g_startupChannelObservation[NSLOT] = {};
static uint8_t g_startupLastGoodChannel[NSLOT] = {};

#define RF_STARTUP_CHANNEL_AUTO_PERSIST_MAX_WRITES_PER_BOOT 4u
static uint8_t g_startupPersistWrites = 0u;

static void
rfStartupChannelMaybePersist(const RfStartupChannelObservation &observation);
static void rfLinkQualityResetWindow(int slot);

#define RF_CHANNEL_HANDOFF_QUIESCENT_MS 250u
#define RF_CHANNEL_HANDOFF_STICK_DEADZONE 2048
#define RF_CHANNEL_HANDOFF_TRIGGER_THRESHOLD 8u
#define RF_CHANNEL_HANDOFF_EARLY_SWITCH_MS 5u
#define RF_CHANNEL_HANDOFF_TARGET_OBSERVE_MS 1200u
#define RF_CHANNEL_HANDOFF_ROLLBACK_QUIET_MS 1000u
#define RF_CHANNEL_HANDOFF_ROLLBACK_ACQUIRE_MS 650u
#define RF_CHANNEL_HANDOFF_HOST_GRACE_MS 4000u
#define RF_E4_RESPONSE_WAIT_US 2500u
#define RF_E4_TIMING_CONTROL 0x50u

enum RfChannelHandoffState : uint8_t {
	RF_CH_IDLE = 0,
	RF_CH_HOP_PENDING = 1,
	RF_CH_QUIET_DWELL = 2,
	RF_CH_ACQUIRE = 3,
	RF_CH_ROLLBACK_QUIET_DWELL = 4,
	RF_CH_ROLLBACK_ACQUIRE = 5,
};

enum RfE4ResponseKind : uint8_t {
	RF_E4_RESP_NONE = 0,
	RF_E4_RESP_ZERO = 1,
	RF_E4_RESP_F1 = 2,
	RF_E4_RESP_OTHER = 3,
};

static uint8_t g_rfChHandoffState = RF_CH_IDLE;
static uint8_t g_rfChHandoffOld = 0;
static uint8_t g_rfChHandoffTarget = 0;
static uint8_t g_rfChHandoffMask = 0;
static unsigned long g_rfChHandoffStartedMs = 0;
// Separate from g_rfChHandoffStartedMs: authorization resets that timer for the
// host-grace window. Accumulating loop-to-loop deltas keeps panel telemetry
// correct across the 32-bit millis() wrap without affecting handoff admission.
static uint64_t g_rfChHandoffTelemetryElapsedMs = 0;
static uint32_t g_rfChHandoffTelemetryLastMs = 0;
static unsigned long g_rfChHandoffPhaseMs = 0;
static bool g_rfChHandoffRequireActivityCycle = true;
static bool g_rfChHandoffManualImmediate = false;
static uint32_t g_rfChHandoffReplyBaseline[NSLOT] = {};

// Decode-time activity latch. Updated from fresh 0x42/0x45/0x47 controller input.
static uint32_t g_rfHopInputSeq[NSLOT] = {};

// Fresh-neutral proof state. Silence/staleness is never equivalent to neutral.
#define RF_CHANNEL_HANDOFF_INPUT_REPORT_FRESH_MS 100u
static uint32_t g_rfHopInputReportSeq[NSLOT] = {};
static unsigned long g_rfHopInputLastReportMs[NSLOT] = {};
bool hasRecentControls(int slot, uint32_t now, uint32_t window)
{
	if (slot < 0 || slot >= NSLOT || !g_slot[slot].used ||
	    !g_connReplyMs[slot] ||
	    now - uint32_t(g_connReplyMs[slot]) >= window)
		return false;
	return !scheduledPolling() ||
	       PollCycle::inputCurrent(now, g_rfHopInputLastReportMs[slot]);
}
static unsigned long g_rfHopInputNeutralSinceMs[NSLOT] = {};
static uint8_t g_rfChHandoffWaitReason = RF_RECOVERY_WAIT_NONE;
static uint16_t g_rfChHandoffNeutralMs = 0;

// One group coordinator handles every frozen live-controller cohort, including a cohort of one.
enum RfChannelGroupPhase : uint8_t {
	RF_GROUP_IDLE = 0,
	RF_GROUP_HOP_PENDING = 1,
	RF_GROUP_AUTHORIZED_WAIT_SWITCH = 2,
	RF_GROUP_TARGET_ACQUIRE = 3,
	RF_GROUP_PARTIAL_WAIT_ROLLBACK = 4,
	RF_GROUP_PARTIAL_ACQUIRE_OLD = 5,
	RF_GROUP_ROLLBACK_WAIT_SWITCH = 6,
	RF_GROUP_ROLLBACK_ACQUIRE_OLD = 7,
};

static bool g_rfChGroupActive = false;
static uint8_t g_rfChGroupPhase = RF_GROUP_IDLE;
static uint8_t g_rfChGroupParticipants = 0;
static uint8_t g_rfChGroupNeutralSeenMask = 0;
static bool g_rfChGroupSawActivitySincePending = false;
static bool g_rfChGroupNeutralStartValid = false;
static unsigned long g_rfChGroupNeutralStartMs = 0;
static uint32_t g_rfChGroupActivitySeqSeen[NSLOT] = {};
static uint32_t g_rfChGroupReportSeqSeen[NSLOT] = {};
static uint8_t g_rfHopInputLastMask[NSLOT] = {};

static void rfChannelNoteDecodedInput(int slot, uint32_t buttons);

uint16_t g_f1ps = 0;
uint16_t g_newps = 0;
// polls/s (GET+relay TXs) last second -- distinguishes loop-starvation from reply-loss
uint16_t g_pollsps = 0;
// last second's CRC-fail and no-reply-in-window counts (wedge diagnosis)
uint16_t g_crcps = 0, g_norxps = 0;
uint16_t g_rfStallRecover = 0;

// RF-stall self-heal thresholds. A genuine worst-case reply gap during normal play is ~1.5s (the
// hapticOnReconnect re-init window); past RF_STALL_MS with us still actively polling, the whole link is wedged,
// not merely blipping. RF_RECOVER_MS rate-limits the recovery so it can't thrash while a stalled link re-syncs.
#define RF_STALL_MS 2500u
#define RF_RECOVER_MS 2000u
// A genuinely WEDGED radio recovers within a power-cycle or two; a controller that is simply OFF / out of
// range never comes back no matter how many times we power-cycle. So after RF_STALL_GIVEUP consecutive
// recoveries that restored NO link, treat it as "controller absent" and stop hammering: back the power-cycle
// off to RF_STALL_BACKOFF_MS (a slow safety-net kick). Discovery beacons keep running throughout, so a
// returning controller still reconnects normally without the power-cycle -- and the aggressive 2s cadence was
// both wasteful and able to disrupt a controller mid-reconnect. The counter resets the moment any slot replies.
#define RF_STALL_GIVEUP 3u
#define RF_STALL_BACKOFF_MS 30000u
// measured avg us between GET-poll fires (vs intended g_pollUs)
uint16_t g_pollPeriodUs = 0;
static uint32_t g_pollDtSum = 0;
static uint16_t g_pollDtCnt = 0;
// smoothed |dBm| of the controller's replies, per slot (0 = none yet)
volatile uint8_t g_linkRssi[NSLOT] = { 0 };
// battery % from the controller's report 0x43 (body[1]); 0 = none yet. Per-slot -- the active controller's
// battery is the most recently seen one (other slots' values stay in their own array slots).
volatile uint8_t g_battery[NSLOT] = { 0 };
// charge state from report 0x43 body[0] (EChargeState: 1=discharging 2=charging 4=charging-done; 0=unknown).
volatile uint8_t g_batteryState[NSLOT] = { 0 };

// Slot the poll loop is currently driving. Set by rfConnStep before each E7/relay/E3, consumed by the
// decode (g_in[g_curSlot]), the haptic flush (per-slot session address), and the per-second stat dump.
int g_curSlot = -1;

// ---- internal counters / timers ----
// Each pipe gets a 2-bit sequence. A shared counter can give one
// controller the same ID each cycle with multiple active slots.
// Captures show slower input with a fixed ID. The controller's
// duplicate detection for different payloads is still unverified.
static uint8_t g_pollPid[NSLOT] = {};
// All link statistics are PER SLOT: each controller's polls/replies/errors are counted (and reported --
// serial stat line, WebUSB blob v13) against that controller only. The old scalar counters merged every
// slot into one number, so the panel couldn't tell "controller B is drowning" from "everything is slow".
// The legacy aggregate snapshots (g_pollsps & co) are now sums over slots, kept for the serial line and the
// blob's pre-v13 fields.
static uint32_t g_stPoll[NSLOT] = {}, g_stF1[NSLOT] = {};
static uint32_t g_stF3 = 0;
// g_stPoll counts true poll CYCLES (one E3 GET per warm slot per cycle). g_stRelay counts relay frames TX'd
// (host/haptic output reports). They were conflated before (every rfConnTx bumped one counter), which made
// "Polls/s" read ~540 (250 polls + ~290 relays) and hid that each relay steals a reply window from its poll.
static uint32_t g_stRelay[NSLOT] = {};
uint16_t g_relayps = 0;
// per-slot per-second snapshots (WebUSB blob v13 / per-controller panel stats)
uint16_t g_slotPollsps[NSLOT] = {}, g_slotF1ps[NSLOT] = {},
	 g_slotNewps[NSLOT] = {};
uint8_t g_slotCrcps[NSLOT] = {}, g_slotNoRxps[NSLOT] = {},
	g_slotRelayps[NSLOT] = {};
static unsigned long g_stMs = 0;
// Per-slot dedupe seq + per-slot new-report counter (the real puck sends 0x45 per controller; merging all
// slots into a single sequence makes one controller "swallow" the other's frame).
static uint8_t g_lastSeq[NSLOT] = { 0 };
static uint8_t g_lastInputRid[NSLOT] = { 0 };
static uint32_t g_stNew[NSLOT] = {};
static uint32_t g_stCrc[NSLOT] = {}, g_stNoRx[NSLOT] = {};
// The controller announced a power-off (F2): its silence is real, not a fade.
static bool g_slotPoweredOff[NSLOT] = {};
static uint32_t g_chF1[3] = { 0, 0, 0 };
// Cycle gate: fires once per g_pollUs; each fire polls every warm slot so all run at ~250 Hz (oversampling
// the controller's ~270 Hz report generation so no fresh trackpad sample is dropped -- see config.h).
static uint32_t g_lastPollUs = 0;
static uint32_t g_connRx = 0;
static unsigned long g_lastSessBeacon = 0, g_lastDisc = 0;
static unsigned long g_lastStream = 0;

// HOST FRAME the bonded controller waits for (IBEX FUN_00019000 verify: b[0]=0x12, b[5]=0xE1, b[6..10]=
// proteus_uuid, b[10..14]=ibex_uuid). Built like PROTEUS FUN_00027e9a. Sent on the shared rendezvous addr;
// the controller filters by the uuids in the payload, then connects.
#include "rf_session_beacons.h"
#include "rf_channel_recovery.h"
#include "rf_ambient_survey.h"
#include "rf_channel_history.h"
#include "rf_channel_journal.h"
#include "rf_journal_builder.h"
#include "rf_channel_evidence.h"
#include "rf_channel_handoff.h"
#include "rf_session_input.h"
#include "rf_radio_reporting.h"
#include "rf_channel_survey.h"
#include "rf_scored_move.h"
#include "rf_channel_decision.h"
#include "rf_session_dispatch.h"
#include "rf_scheduled_jobs.h"

void rfLinkTask()
{
	using transport::Grant;
	auto &owner = transport::scheduler();
	owner.leased = radioInFlight;
	if (!owner.run(Grant::Startup, []() {
		    if (!policyStarted)
			    policyStartup();
		    if (sweeping)
			    startupStep(g_rfHost && g_connOn &&
					millis() - g_connCooldown < 2400u &&
					!anySlotLinkUp() &&
					!g_ambientSurveyManual);
	    }))
		return;
	if (!owner.run(Grant::Handoff, rfChannelHandoffTask))
		return;
	owner.run(Grant::Journal, rfJournalBuilderTask);
	if (rfChannelHandoffOwnsRadio())
		return;
	rfStartupChannelTask();
	const bool completed = afterAsync;
	if (!afterAsync && g_connOn && millis() - g_connCooldown > 2500 &&
	    !owner.run(scheduledPolling() ? Grant::Async : Grant::Control,
		       rfConnStep))
		return;
	afterAsync = false;
	owner.run(Grant::Control, []() {
		// Host-frame beacon: sent continuously, INCLUDING while connected. The controller uses the periodic E1 (the
		// real puck's per-hop-cycle announce) to stay synced and keep answering polls at full rate; suppressing it
		// drops the reply rate from ~210/s to ~38/s. Paused only during the post-disconnect cooldown so a controller
		// that's powering off isn't immediately re-woken/reconnected.
		if (!scheduledPolling() && g_rfHost &&
		    millis() - g_connCooldown > 2500) {
			bool connNow = anySlotLinkUp();
			// The compatibility path advertises each address.
			auto advertise = [&](bool discovery) {
				for (int s = 0; s < NSLOT; ++s)
					rfHostFrameOnce(s, discovery);
			};
			// session keepalive on the clean channel: every loop while connecting (fast), every 25ms once connected
			// (every-loop beaconing also hammers the session ch and steals reply slots from the poll). The real puck
			// sends NO E1 on its session channel; gated by g_e1keepalive ('m') so this can be A/B'd on hardware --
			// but it stays ON by default because OpenPuck's shared-address model relies on E1 to advertise the session.
			if (g_e1keepalive &&
			    millis() - g_lastSessBeacon >= (connNow ? 25u :

								      0u)) {
				g_lastSessBeacon = millis();
				g_rfCh = g_sessCh;
				advertise(false);
			}
			// discovery beacon on ch2 (where a searching controller looks): every loop when nothing is
			// connected (fastest cold-boot/late-joiner connect), every 200ms once ANY controller is linked.
			// Matches main: while a slot is connected, ch2 discovery shares g_sessCh's air budget, so beaconing
			// faster than 200ms (the old allUp-gated 40ms path) just steals reply windows from the connected
			// controller -> reply-rate sag -> >1500ms gaps -> spurious hapticOnReconnect re-init. A late joiner
			// still enumerates within ~1s at 200ms.
			if (millis() - g_lastDisc >= (connNow ? 200u :

								0u)) {
				g_lastDisc = millis();
				g_rfCh = 2;
				advertise(true);
			}
		}
	});

	// Release stale input on a per-slot link-drop edge. g_in[s] is refreshed ONLY
	// by the 0x45 decode on a fresh reply, so once a controller goes silent the
	// last-decoded input is frozen in place: STREAM modes (Switch Hori/Pro, PS5,
	// DS4-gyro) keep emitting it every cycle, and PUSH modes (Steam/puck, Xbox)
	// leave the host holding their last report -- a feathered trigger, or a
	// "release" frame that was the one lost in the gap, stays asserted for the
	// whole outage (the stuck / false-trigger symptom, most visible on the analog
	// triggers). On the up->down edge, zero g_in[s] (neutralizes the stream modes)
	// and push one synthetic neutral 0x45 through the active push mode's normal
	// build path (neutralizes Steam/puck -- including held lizard keys/mouse --
	// and Xbox; a no-op for stream modes, which don't override onReport45). The
	// next real 0x45 on reconnect refills everything. PS3 already streams its own
	// neutral when no slot is live, so it needs nothing here.
	{
		static bool wasUp[NSLOT] = {};
		static const uint8_t neutral45[46] = { 0x45 };
		for (int s = 0; s < NSLOT; s++) {
			bool up = g_slot[s].used && g_connReplyMs[s] != 0 &&
				  (millis() - g_connReplyMs[s] < 300u);
			// An ACK proves contact but cannot extend the life of held controls.
			if (scheduledPolling())
				up = up && PollCycle::inputCurrent(
						   millis(),
						   g_rfHopInputLastReportMs[s]);
			if (wasUp[s] && !up) {
				streamClear(s);
				memset(&g_in[s], 0, sizeof g_in[s]);
				tritonTimestamp47Reset((uint8_t)s);
				// Duplicate data must not reassert the released buttons.
				// A genuine RF disconnect resets sequence identity below.
				if (g_active)
					g_active->onReport45(s, neutral45, true,
							     sizeof neutral45);
			}
			if (!up && (!scheduledPolling() || !g_connReplyMs[s] ||
				    millis() - g_connReplyMs[s] >= 300u))
				g_lastInputRid[s] = 0;
			wasUp[s] = up;
		}
	}

	// ---- RF stall self-heal -------------------------------------------------------------------------------
	// Field wedge: the controllers stay powered and show a SOLID (connected) light, the puck keeps issuing E3
	// polls + E1 beacons (radio TX is provably alive -- a power-cycled controller still re-adopts the session
	// and goes solid against this puck), yet NOT ONE slot decodes a reply for seconds. The link reads down, no
	// input reaches the host, and it never recovers on its own -- only a puck REPLUG fixes it. rfConfig() already
	// re-disables (TASKS_DISABLE) the radio before every poll, so whatever this is survives a TASKS_DISABLE; the
	// only thing that clears it is a full peripheral reset -- exactly what the replug does. So when the WHOLE
	// link has been silent past RF_STALL_MS while we're still actively polling a slot that WAS connected, do the
	// replug's job for the radio: power-cycle NRF_RADIO (POWER=0/1 clears every RADIO register; the next
	// rfConnTx/rfHostFrameOnce re-applies all config via rfConfig()) and drop the connected-mode latches so
	// polling/beaconing resume and the handshake re-runs from a clean slate. Gated on EVERY used+previously-
	// connected slot being stalled, so one controller walking off (others still live) never trips it; the
	// cooldown gate keeps it from firing while a controller is intentionally powering off; rate-limited so it
	// cannot thrash. g_rfStallRecover is surfaced to the panel so the wedge -- and its recovery -- is observable.
	if (g_connOn && g_curSlot >= 0 && millis() - g_connCooldown > 2500) {
		static unsigned long lastRecoverMs = 0;
		static uint8_t consecStall = 0;
		unsigned long nowMs2 = millis();
		bool anyEverConnected = false, allStalled = true;
		for (int s = 0; s < NSLOT; s++) {
			if (!(g_slot[s].used && g_connReplyMs[s] != 0))
				continue;
			anyEverConnected = true;
			if ((uint32_t)(nowMs2 - g_connReplyMs[s]) < RF_STALL_MS)
				allStalled = false;
		}
		// Any slot alive -> a recovery worked (or we were never stalled): reset the give-up counter.
		if (!allStalled)
			consecStall = 0;
		// Back off once we've power-cycled RF_STALL_GIVEUP times with nothing coming back (controller absent,
		// not a wedged radio): slow the retry to RF_STALL_BACKOFF_MS instead of hammering every RF_RECOVER_MS.
		uint32_t interval = (consecStall < RF_STALL_GIVEUP) ?
					    RF_RECOVER_MS :
					    RF_STALL_BACKOFF_MS;
		if (anyEverConnected && allStalled &&
		    (uint32_t)(nowMs2 - lastRecoverMs) > interval) {
			lastRecoverMs = nowMs2;
			g_rfStallRecover++;
			faultDiagTrace(FR_HEAL, g_rfStallRecover);
			if (consecStall < 255)
				consecStall++;
			NRF_RADIO->POWER = 0;
			NRF_RADIO->POWER = 1;
			g_connCooldown = 0;
			g_connSt = 0;
			g_connStep = 0;
			if (Serial.availableForWrite() > 110)
				Serial.printf(
					"# RF STALL (#%u consec=%u%s) -> radio power-cycle + reconnect\n",
					g_rfStallRecover, consecStall,
					consecStall >= RF_STALL_GIVEUP ?
						" BACKOFF" :
						"");
		}
	}

	{
		// remote wakeup on new RF controller connection (any slot)
		static bool wasRfConn = false;
		bool nowRfConn = anySlotLinkUp();
		if (nowRfConn && !wasRfConn && USBDevice.suspended()) {
			USBDevice.remoteWakeup();
			ledWakePulse();
			// post-resume nudge (host needs real input to actually wake)
			if (g_active)
				g_active->wakeEvent();
		}
		wasRfConn = nowRfConn;
	}
	// Evaluate the completed link-quality window and request recovery only through the policy gate.
	owner.run(Grant::Journal, []() {
		if (!rfJournalBuilderActive())
			rfChannelHistoryMaybeCheckpoint(millis());
	});
	rfLinkQualityTask();
	channelTask();
	if (!scheduledPolling() || g_ambientSurveyManual ||
	    rfJournalBuilderActive())
		owner.run(Grant::Maintenance, rfAmbientSurveyTask);
	if (g_connOn && millis() - g_stMs >= 1000) {
		// Per-slot snapshots first (blob v13 / per-controller panel stats), then the legacy aggregates as
		// their sums (serial stat line + pre-v13 blob fields).
		uint32_t tPoll = 0, tF1 = 0, tNew = 0, tCrc = 0, tNoRx = 0,
			 tRelay = 0;
		for (int s = 0; s < NSLOT; s++) {
			g_slotPollsps[s] = (uint16_t)g_stPoll[s];
			g_slotF1ps[s] = (uint16_t)g_stF1[s];
			g_slotNewps[s] = (uint16_t)g_stNew[s];
			g_slotCrcps[s] =
				(uint8_t)(g_stCrc[s] > 255 ? 255 : g_stCrc[s]);
			g_slotNoRxps[s] = (uint8_t)(g_stNoRx[s] > 255 ?
							    255 :
							    g_stNoRx[s]);
			g_slotRelayps[s] = (uint8_t)(g_stRelay[s] > 255 ?
							     255 :
							     g_stRelay[s]);
			tPoll += g_stPoll[s];
			tF1 += g_stF1[s];
			tNew += g_stNew[s];
			tCrc += g_stCrc[s];
			tNoRx += g_stNoRx[s];
			tRelay += g_stRelay[s];
			g_stPoll[s] = g_stF1[s] = g_stNew[s] = 0;
			g_stCrc[s] = g_stNoRx[s] = g_stRelay[s] = 0;
		}
		g_f1ps = (uint16_t)tF1;
		g_newps = (uint16_t)tNew;
		g_pollsps = (uint16_t)tPoll;
		g_relayps = (uint16_t)tRelay;
		g_crcps = (uint16_t)tCrc;
		g_norxps = (uint16_t)tNoRx;
		g_pollPeriodUs =
			g_pollDtCnt ? (uint16_t)(g_pollDtSum / g_pollDtCnt) : 0;
		g_pollDtSum = 0;
		g_pollDtCnt = 0;
		// Require room for the WHOLE line (~85B): CDC write() has NO timeout -- it spins yield() until the host
		// drains, so a guard smaller than the line lets write() start, fill the FIFO mid-line, then spin loop()
		// forever if the serial host stalls -> watchdog hang. (This exact line, guarded at >70 for an ~85B line,
		// was the confirmed diagnostic-induced hang: the capture ended truncated mid-"# stat".)
		if (Serial.availableForWrite() > 130)
			Serial.printf(
				"# stat polls=%lu/s F1=%lu/s new=%lu/s F3=%lu/s(v%d) e7b=%u crcfail=%lu noRx=%lu slot=%d\n",
				(unsigned long)tPoll, (unsigned long)tF1,
				(unsigned long)tNew, (unsigned long)g_stF3,
				(int8_t)g_connF3v, g_e7b, (unsigned long)tCrc,
				(unsigned long)tNoRx, g_curSlot);
		g_stF3 = 0;
		g_chF1[0] = g_chF1[1] = g_chF1[2] = 0;
		g_stMs = millis();
	}
	if (completed && scheduledPolling() && pollAsyncSelected())
		owner.run(Grant::Async, scheduleAuxiliary);
}
