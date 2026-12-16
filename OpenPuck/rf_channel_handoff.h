#include "adaptive_map.h"
#pragma once

#define RF_HOP_ACT_DIGITAL 0x01u
#define RF_HOP_ACT_LSTICK 0x02u
#define RF_HOP_ACT_RSTICK 0x04u
#define RF_HOP_ACT_LT 0x08u
#define RF_HOP_ACT_RT 0x10u
#define RF_HOP_ACT_LPAD 0x20u
#define RF_HOP_ACT_RPAD 0x40u

static int32_t rfHopAbs16(int16_t v)
{
	return v == (int16_t)0x8000 ? 32768 :
				      (v < 0 ? -(int32_t)v : (int32_t)v);
}

static uint8_t rfChannelDecodedActivity(int slot, uint32_t buttons)
{
	if (slot < 0 || slot >= NSLOT)
		return 0;
	const PuckInput &in = g_in[slot];
	const uint32_t digitalMask =
		TB_A | TB_B | TB_X | TB_Y | TB_QAM | TB_R3 | TB_VIEW | TB_R4 |
		TB_R5 | TB_RB | TB_DDN | TB_DRT | TB_DLF | TB_DUP | TB_MENU |
		TB_L3 | TB_STEAM | TB_L4 | TB_L5 | TB_LB | TB_RPADC | TB_LPADC |
		TB_R2 | TB_L2 | TB_TOUCH | TB_MUTE;
	uint8_t activity = 0;
	if (buttons & digitalMask)
		activity |= RF_HOP_ACT_DIGITAL;
	if (rfHopAbs16(in.lx) > RF_CHANNEL_HANDOFF_STICK_DEADZONE ||
	    rfHopAbs16(in.ly) > RF_CHANNEL_HANDOFF_STICK_DEADZONE)
		activity |= RF_HOP_ACT_LSTICK;
	if (rfHopAbs16(in.rx) > RF_CHANNEL_HANDOFF_STICK_DEADZONE ||
	    rfHopAbs16(in.ry) > RF_CHANNEL_HANDOFF_STICK_DEADZONE)
		activity |= RF_HOP_ACT_RSTICK;
	if (in.lt > RF_CHANNEL_HANDOFF_TRIGGER_THRESHOLD)
		activity |= RF_HOP_ACT_LT;
	if (in.rt > RF_CHANNEL_HANDOFF_TRIGGER_THRESHOLD)
		activity |= RF_HOP_ACT_RT;

	// Only decoded touch bits are authoritative pad activity. Coordinates and
	// pressure may remain noisy or undefined at idle and are not handoff evidence.
	if (buttons & TB_LPADT)
		activity |= RF_HOP_ACT_LPAD;
	if (buttons & TB_RPADT)
		activity |= RF_HOP_ACT_RPAD;
	return activity;
}

static void rfChannelNoteDecodedInput(int slot, uint32_t buttons)
{
	if (slot < 0 || slot >= NSLOT)
		return;
	const uint8_t activity = rfChannelDecodedActivity(slot, buttons);
	const unsigned long reportNow = millis();
	const bool priorFresh =
		g_rfHopInputLastReportMs[slot] &&
		(uint32_t)(reportNow - g_rfHopInputLastReportMs[slot]) <=
			RF_CHANNEL_HANDOFF_INPUT_REPORT_FRESH_MS;
	if (activity) {
		g_rfHopInputNeutralSinceMs[slot] = 0;
	} else if (!priorFresh || g_rfHopInputLastMask[slot] != 0u ||
		   !g_rfHopInputNeutralSinceMs[slot]) {
		// A stale gap is never credited as neutral time. Start (or restart)
		// the continuous neutral interval only on a fresh decoded report.
		g_rfHopInputNeutralSinceMs[slot] = reportNow ? reportNow : 1u;
	}
	g_rfHopInputLastMask[slot] = activity;
	g_rfHopInputLastReportMs[slot] = reportNow;
	g_rfHopInputReportSeq[slot]++;
	if (activity)
		g_rfHopInputSeq[slot]++;
}

bool rfChannelHandoffHostGrace(int slot)
{
	if (g_rfChHandoffState == RF_CH_IDLE ||
	    g_rfChHandoffState == RF_CH_HOP_PENDING || slot < 0 ||
	    slot >= NSLOT)
		return false;
	if (!(g_rfChHandoffMask & (uint8_t)(1u << slot)))
		return false;
	return (uint32_t)(millis() - g_rfChHandoffStartedMs) <
	       RF_CHANNEL_HANDOFF_HOST_GRACE_MS;
}

static bool rfChannelHandoffOwnsRadio()
{
	return g_rfChHandoffState == RF_CH_QUIET_DWELL ||
	       g_rfChHandoffState == RF_CH_ROLLBACK_QUIET_DWELL;
}

static void rfChannelSnapshotReplies(uint8_t mask)
{
	for (uint8_t s = 0; s < NSLOT; s++)
		if (mask & (uint8_t)(1u << s))
			g_rfChHandoffReplyBaseline[s] = g_connReplyMs[s];
}

static bool rfChannelFreshReply(uint8_t mask, unsigned long now)
{
	if (!mask)
		return false;
	for (uint8_t s = 0; s < NSLOT; s++) {
		if (!(mask & (uint8_t)(1u << s)))
			continue;
		if (!g_connReplyMs[s] ||
		    g_connReplyMs[s] == g_rfChHandoffReplyBaseline[s] ||
		    (uint32_t)(now - g_connReplyMs[s]) >= 80u)
			return false;
	}
	return true;
}

static uint8_t rfE4FastResponseTxn(uint8_t fromCh, uint8_t toCh, uint8_t mask)
{
	int slot = rfChannelMaskSlot(mask);
	if (slot < 0)
		return RF_E4_RESP_NONE;

	const uint8_t txS1 = pollS1(g_pollPid[slot]++);

	// Use the validated EasyDMA TX-to-RX response-turn sequence.
	memset(rftx, 0, sizeof rftx);
	rftx[0] = 4;
	rftx[1] = txS1;
	rftx[2] = 0xE4;
	rftx[3] = toCh;
	rftx[4] = 0x02;
	rftx[5] = RF_E4_TIMING_CONTROL;

	rfConfig(fromCh);
	rfSetAddr(g_sessBase[slot], g_sessPrefix[slot]);
	NRF_RADIO->PACKETPTR = (uint32_t)rftx;
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk |
			    RADIO_SHORTS_END_DISABLE_Msk |
			    RADIO_SHORTS_DISABLED_RXEN_Msk;

	NRF_RADIO->EVENTS_READY = 0;
	NRF_RADIO->EVENTS_ADDRESS = 0;
	NRF_RADIO->EVENTS_PAYLOAD = 0;
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->EVENTS_DISABLED = 0;
#if defined(RADIO_EVENTS_CRCOK_EVENTS_CRCOK_Msk)
	NRF_RADIO->EVENTS_CRCOK = 0;
#endif
#if defined(RADIO_EVENTS_CRCERROR_EVENTS_CRCERROR_Msk)
	NRF_RADIO->EVENTS_CRCERROR = 0;
#endif

	const uint32_t txStartUs = firmwareMicros();
	NRF_RADIO->TASKS_TXEN = 1;

	// Synchronize on TX END and clear TX-owned latches before RX observation.
	while (!NRF_RADIO->EVENTS_END &&
	       (uint32_t)(firmwareMicros() - txStartUs) < 2500u) {
	}

	if (!NRF_RADIO->EVENTS_END) {
		NRF_RADIO->SHORTS = 0;
		NRF_RADIO->EVENTS_DISABLED = 0;
		NRF_RADIO->TASKS_DISABLE = 1;
		const uint32_t stopUs = firmwareMicros();
		while (!NRF_RADIO->EVENTS_DISABLED &&
		       (uint32_t)(firmwareMicros() - stopUs) < 500u) {
		}
		NRF_RADIO->EVENTS_DISABLED = 0;
		NRF_RADIO->PACKETPTR = (uint32_t)rfrx;
		return RF_E4_RESP_NONE;
	}

	const uint32_t e4Primask = __get_PRIMASK();
	__disable_irq();
	NRF_RADIO->EVENTS_READY = 0;
	NRF_RADIO->EVENTS_ADDRESS = 0;
	NRF_RADIO->EVENTS_PAYLOAD = 0;
	NRF_RADIO->EVENTS_END = 0;
#if defined(RADIO_EVENTS_CRCOK_EVENTS_CRCOK_Msk)
	NRF_RADIO->EVENTS_CRCOK = 0;
#endif
#if defined(RADIO_EVENTS_CRCERROR_EVENTS_CRCERROR_Msk)
	NRF_RADIO->EVENTS_CRCERROR = 0;
#endif
	__set_PRIMASK(e4Primask);

	bool sawEnd = false;
	const uint32_t rxWaitStartUs = firmwareMicros();
	while ((uint32_t)(firmwareMicros() - rxWaitStartUs) <
	       RF_E4_RESPONSE_WAIT_US) {
		if (NRF_RADIO->EVENTS_END) {
			sawEnd = true;
			break;
		}
	}

	uint8_t kind = RF_E4_RESP_NONE;
	if (sawEnd && (NRF_RADIO->CRCSTATUS & 1u) != 0) {
		const uint8_t rxLen = rftx[0];
		const uint8_t rxS1 = rftx[1];
		if ((rxS1 & 0x07u) == (txS1 & 0x07u)) {
			if (rxLen == 0u)
				kind = RF_E4_RESP_ZERO;
			else if (rxLen <= 96u && rftx[2] == 0xF1u)
				kind = RF_E4_RESP_F1;
			else
				kind = RF_E4_RESP_OTHER;
		}
	}

	NRF_RADIO->SHORTS = 0;
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->TASKS_DISABLE = 1;
	const uint32_t stopUs = firmwareMicros();
	while (!NRF_RADIO->EVENTS_DISABLED &&
	       (uint32_t)(firmwareMicros() - stopUs) < 500u) {
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->PACKETPTR = (uint32_t)rfrx;

	return kind;
}

static void rfChannelGroupReset()
{
	g_rfChGroupActive = false;
	g_rfChGroupPhase = RF_GROUP_IDLE;
	g_rfChGroupParticipants = 0;
	g_rfChGroupNeutralSeenMask = 0;
	g_rfChGroupSawActivitySincePending = false;
	g_rfChGroupNeutralStartValid = false;
	g_rfChGroupNeutralStartMs = 0;
	g_rfChHandoffManualImmediate = false;
	g_rfChHandoffTelemetryElapsedMs = 0;
	g_rfChHandoffTelemetryLastMs = 0;
	g_rfChHandoffWaitReason = RF_RECOVERY_WAIT_NONE;
	g_rfChHandoffNeutralMs = 0;
	memset(g_rfChGroupActivitySeqSeen, 0,
	       sizeof g_rfChGroupActivitySeqSeen);
	memset(g_rfChGroupReportSeqSeen, 0, sizeof g_rfChGroupReportSeqSeen);
}

static void rfChannelGroupSnapshotInputSeqs(uint8_t mask)
{
	for (uint8_t s = 0; s < NSLOT; s++) {
		const uint8_t bit = (uint8_t)(1u << s);
		if (!(mask & bit))
			continue;
		g_rfChGroupActivitySeqSeen[s] = g_rfHopInputSeq[s];
		g_rfChGroupReportSeqSeen[s] = g_rfHopInputReportSeq[s];
	}
}

static void rfChannelGroupResetNeutralProof()
{
	g_rfChGroupNeutralSeenMask = 0;
	g_rfChGroupNeutralStartValid = false;
	g_rfChGroupNeutralStartMs = 0;
}

static void rfChannelGroupAbort()
{
	g_rfChHandoffState = RF_CH_IDLE;
	rfChannelGroupReset();
}

static bool rfChannelGroupBegin(uint8_t oldCh, uint8_t newCh, uint8_t mask,
				unsigned long now, bool manualImmediate)
{
	if (g_channelLock)
		return false;
	if (!mask)
		return false;

	// Drop any partially accumulated old-channel QoS window before the
	// transition can retune the session and accidentally attribute it elsewhere.
	for (int s = 0; s < NSLOT; s++)
		rfLinkQualityResetWindow(s);
	g_linkQualityCheckMs = now;
	g_qosCheckMs = now;

	g_rfChHandoffOld = oldCh;
	g_rfChHandoffTarget = newCh;
	g_rfChHandoffMask = mask;
	g_rfChHandoffStartedMs = now;
	g_rfChHandoffTelemetryElapsedMs = 0;
	g_rfChHandoffTelemetryLastMs = (uint32_t)now;
	g_rfChHandoffPhaseMs = now;
	g_rfChHandoffRequireActivityCycle = true;
	g_rfChHandoffManualImmediate = manualImmediate;
	g_rfChHandoffWaitReason = manualImmediate ?
					  RF_RECOVERY_WAIT_NONE :
					  RF_RECOVERY_WAIT_FRESH_REPORT;
	g_rfChHandoffNeutralMs = 0;

	g_rfChGroupActive = true;
	g_rfChGroupPhase = RF_GROUP_HOP_PENDING;
	g_rfChGroupParticipants = mask;
	g_rfChGroupSawActivitySincePending = false;
	rfChannelGroupResetNeutralProof();
	rfChannelGroupSnapshotInputSeqs(mask);
	g_rfChHandoffState = RF_CH_HOP_PENDING;
	return true;
}

static bool rfChannelGroupFreshNeutral(unsigned long now)
{
	// The participant set is frozen. A join/leave before E4 means this
	// degradation episode could not migrate safely; abandon it and require a
	// cooldown plus fresh QoS proof rather than carrying a stale target.
	const uint8_t liveMask = rfChannelLiveMask(now);
	if (liveMask != g_rfChGroupParticipants) {
		const uint8_t failedTarget = g_rfChHandoffTarget;
		rfChannelGroupAbort();
		rfChannelRecoveryAbandonAutomaticAttempt(failedTarget, now);
		return false;
	}
	for (uint8_t s = 0; s < NSLOT; s++) {
		const uint8_t bit = (uint8_t)(1u << s);
		if (!(g_rfChGroupParticipants & bit))
			continue;
		if (g_rfHopInputReportSeq[s] != g_rfChGroupReportSeqSeen[s]) {
			g_rfChGroupReportSeqSeen[s] = g_rfHopInputReportSeq[s];
			g_rfChGroupNeutralSeenMask |= bit;
		}
	}
	if (g_rfChGroupNeutralSeenMask != g_rfChGroupParticipants) {
		g_rfChHandoffWaitReason = RF_RECOVERY_WAIT_FRESH_REPORT;
		g_rfChHandoffNeutralMs = 0;
		return false;
	}
	uint32_t cohortNeutralMs = 0xFFFFFFFFu;
	for (uint8_t s = 0; s < NSLOT; s++) {
		const uint8_t bit = (uint8_t)(1u << s);
		if (!(g_rfChGroupParticipants & bit))
			continue;
		if (g_rfHopInputLastMask[s] != 0u) {
			g_rfChHandoffWaitReason = RF_RECOVERY_WAIT_INPUT_ACTIVE;
			g_rfChHandoffNeutralMs = 0;
			return false;
		}
		if (!g_rfHopInputLastReportMs[s] ||
		    (uint32_t)(now - g_rfHopInputLastReportMs[s]) >
			    RF_CHANNEL_HANDOFF_INPUT_REPORT_FRESH_MS ||
		    !g_rfHopInputNeutralSinceMs[s]) {
			g_rfChHandoffWaitReason = RF_RECOVERY_WAIT_FRESH_REPORT;
			g_rfChHandoffNeutralMs = 0;
			return false;
		}
		const uint32_t neutralMs =
			(uint32_t)(now - g_rfHopInputNeutralSinceMs[s]);
		if (neutralMs < cohortNeutralMs)
			cohortNeutralMs = neutralMs;
	}
	if (cohortNeutralMs < RF_CHANNEL_HANDOFF_QUIESCENT_MS) {
		g_rfChHandoffWaitReason = RF_RECOVERY_WAIT_NEUTRAL_DWELL;
		g_rfChHandoffNeutralMs = cohortNeutralMs > 0xFFFFu ?
						 0xFFFFu :
						 (uint16_t)cohortNeutralMs;
		return false;
	}
	g_rfChHandoffWaitReason = RF_RECOVERY_WAIT_NONE;
	g_rfChHandoffNeutralMs = RF_CHANNEL_HANDOFF_QUIESCENT_MS;
	return true;
}

enum class TransferPhase : uint8_t { Authorize, Reconcile, Rollback };
static TransferPhase transferPhase;
static uint8_t remainingTransfers;
static bool transferChannel(TransferPhase op, bool continuing = false);
static void finishTransferPhase(bool ok)
{
	if (remainingTransfers &&
	    (ok || transferPhase != TransferPhase::Authorize) &&
	    transferChannel(transferPhase, true))
		return;
	remainingTransfers = 0;
	if (transferPhase == TransferPhase::Authorize) {
		g_rfChGroupPhase = ok ? RF_GROUP_AUTHORIZED_WAIT_SWITCH :
					RF_GROUP_PARTIAL_WAIT_ROLLBACK;
		g_rfChHandoffState = ok ? RF_CH_QUIET_DWELL :
					  RF_CH_ROLLBACK_QUIET_DWELL;
	} else if (transferPhase == TransferPhase::Reconcile) {
		g_rfChGroupPhase = RF_GROUP_PARTIAL_ACQUIRE_OLD;
		g_rfChHandoffState = RF_CH_ROLLBACK_ACQUIRE;
	} else {
		g_rfChGroupPhase = RF_GROUP_ROLLBACK_WAIT_SWITCH;
		g_rfChHandoffState = RF_CH_ROLLBACK_QUIET_DWELL;
	}
	g_rfChHandoffPhaseMs = millis();
}
static bool transferChannel(TransferPhase op, bool continuing)
{
	if (!strictSwitchPolling())
		return false;
	if (!continuing)
		remainingTransfers = g_rfChGroupParticipants;
	const int s = rfChannelMaskSlot(remainingTransfers);
	if (s < 0)
		return false;
	remainingTransfers &= ~(1u << s);
	bool forward = op == TransferPhase::Authorize;
	if (forward && !continuing) {
		linkStatsHandoff(g_rfChGroupParticipants);
		g_rfChHandoffStartedMs = millis();
	}
	transferPhase = op;
	uint8_t data[] = { 0xe4,
			   forward ? g_rfChHandoffTarget : g_rfChHandoffOld, 2,
			   RF_E4_TIMING_CONTROL };
	exchange.begin(s, forward ? g_rfChHandoffOld : g_rfChHandoffTarget,
		       g_pollPid[s]++, 0, 0);
	exchange.stage = ExchangeStage::Handoff;
	radioBeat(5, s, exchange.channel, false);
	if (!pollAsyncArm(exchange, data, sizeof data)) {
		link3Fault(s);
		radioBeat(0, s, exchange.channel, false);
		exchange.stage = ExchangeStage::Idle;
		if (forward && !continuing)
			rfChannelGroupAbort();
		else
			finishTransferPhase(false);
	}
	return true;
}
static bool rfChannelGroupAuthorizeAll()
{
	linkStatsHandoff(g_rfChGroupParticipants);
	g_rfChHandoffStartedMs = millis();
	for (uint8_t s = 0; s < NSLOT; s++) {
		const uint8_t bit = (uint8_t)(1u << s);
		if (!(g_rfChGroupParticipants & bit))
			continue;

		const uint8_t kind = rfE4FastResponseTxn(
			g_rfChHandoffOld, g_rfChHandoffTarget, bit);
		if (kind != RF_E4_RESP_ZERO && kind != RF_E4_RESP_F1)
			return false;
	}
	return true;
}

static void rfChannelGroupRollback(uint8_t mask)
{
	for (uint8_t s = 0; s < NSLOT; s++) {
		const uint8_t bit = (uint8_t)(1u << s);
		if (!(mask & bit))
			continue;
		(void)rfE4FastResponseTxn(g_rfChHandoffTarget, g_rfChHandoffOld,
					  bit);
	}
}

static uint8_t g_channelPolicyPending = 0, g_channelPolicyFrom = 0;
static void rfChannelGroupHandoffTask(unsigned long now)
{
	if (!g_rfChGroupActive)
		return;

	g_rfChHandoffTelemetryElapsedMs +=
		(uint32_t)((uint32_t)now - g_rfChHandoffTelemetryLastMs);
	g_rfChHandoffTelemetryLastMs = (uint32_t)now;

	if (g_rfChGroupPhase == RF_GROUP_HOP_PENDING) {
		// Only an uncommitted, hitch-driven request may expire here.
		if (g_channelPolicyPending == g_rfChHandoffTarget &&
		    !g_rfChHandoffManualImmediate &&
		    (now - g_rfChHandoffStartedMs >= 1000u ||
		     (cfgExtRead(CFG_EXT_HITCH_MOVES) != 1 &&
		      !strictSwitchPolling()))) {
			rfChannelGroupAbort();
			return;
		}
		if (g_rfChHandoffManualImmediate) {
			// The manual cohort is frozen when the request is accepted. A
			// participant aging out after that point is adjudicated by its E4
			// response instead of aborting before authorization starts. A new
			// recently-heard controller outside the frozen cohort is different:
			// do not strand it on the old channel.
			if (rfChannelLiveMask(now) &
			    (uint8_t)~g_rfChGroupParticipants) {
				rfChannelGroupAbort();
				return;
			}
		} else {
			if (!rfChannelGroupFreshNeutral(now))
				return;
			g_rfChHandoffRequireActivityCycle = false;
		}
		g_rfChGroupSawActivitySincePending = false;
		rfChannelGroupResetNeutralProof();

		if (transferChannel(TransferPhase::Authorize))
			return;
		if (!rfChannelGroupAuthorizeAll()) {
			// A missing/invalid E4 response never proves that a participant
			// stayed on the old channel.  Treat the whole frozen cohort as
			// potentially moved, allow the 5-ms switch interval, then issue
			// target->old reconciliation attempts to every participant.
			g_rfChGroupPhase = RF_GROUP_PARTIAL_WAIT_ROLLBACK;
			g_rfChHandoffState = RF_CH_ROLLBACK_QUIET_DWELL;
			g_rfChHandoffPhaseMs = millis();
			return;
		}

		g_rfChGroupPhase = RF_GROUP_AUTHORIZED_WAIT_SWITCH;
		g_rfChHandoffState = RF_CH_QUIET_DWELL;
		g_rfChHandoffPhaseMs = millis();
		return;
	}

	if (g_rfChGroupPhase == RF_GROUP_AUTHORIZED_WAIT_SWITCH) {
		if ((uint32_t)(now - g_rfChHandoffPhaseMs) <
		    RF_CHANNEL_HANDOFF_EARLY_SWITCH_MS)
			return;
		rfChannelSnapshotReplies(g_rfChGroupParticipants);
		g_sessCh = g_rfChHandoffTarget;
		for (int s = 0; s < NSLOT; s++)
			rfLinkQualityResetWindow(s);
		g_linkQualityCheckMs = now;
		g_qosCheckMs = now;
		rfChannelHistorySyncResidence();
		g_rfChHandoffPhaseMs = now;
		g_rfChHandoffState = RF_CH_ACQUIRE;
		g_rfChGroupPhase = RF_GROUP_TARGET_ACQUIRE;
		return;
	}

	if (g_rfChGroupPhase == RF_GROUP_TARGET_ACQUIRE) {
		if (rfChannelFreshReply(g_rfChGroupParticipants, now)) {
			const bool automatic = !g_rfChHandoffManualImmediate;
			g_rfChHandoffState = RF_CH_IDLE;
			g_lastChannelHopMs = now;
			g_qosLastHopMs = now;
			if (automatic) {
				g_recoveryTargetChannel = 0;
				rfChannelRecoverySyncResidence();
			}
			rfChannelGroupReset();
			return;
		}
		if ((uint32_t)(now - g_rfChHandoffPhaseMs) <
		    RF_CHANNEL_HANDOFF_TARGET_OBSERVE_MS)
			return;
		if (transferChannel(TransferPhase::Rollback))
			return;
		rfChannelGroupRollback(g_rfChGroupParticipants);
		g_rfChGroupPhase = RF_GROUP_ROLLBACK_WAIT_SWITCH;
		g_rfChHandoffState = RF_CH_ROLLBACK_QUIET_DWELL;
		g_rfChHandoffPhaseMs = millis();
		return;
	}

	if (g_rfChGroupPhase == RF_GROUP_PARTIAL_WAIT_ROLLBACK) {
		if ((uint32_t)(now - g_rfChHandoffPhaseMs) <
		    RF_CHANNEL_HANDOFF_EARLY_SWITCH_MS)
			return;
		rfChannelSnapshotReplies(g_rfChGroupParticipants);
		if (transferChannel(TransferPhase::Reconcile))
			return;
		rfChannelGroupRollback(g_rfChGroupParticipants);
		g_rfChGroupPhase = RF_GROUP_PARTIAL_ACQUIRE_OLD;
		g_rfChHandoffState = RF_CH_ROLLBACK_ACQUIRE;
		g_rfChHandoffPhaseMs = millis();
		return;
	}

	if (g_rfChGroupPhase == RF_GROUP_PARTIAL_ACQUIRE_OLD) {
		if (rfChannelFreshReply(g_rfChGroupParticipants, now)) {
			const bool automatic = !g_rfChHandoffManualImmediate;
			const uint8_t failedTarget = g_rfChHandoffTarget;
			rfChannelGroupAbort();
			if (automatic)
				rfChannelRecoveryAbandonAutomaticAttempt(
					failedTarget, now);
			return;
		}
		if ((uint32_t)(now - g_rfChHandoffPhaseMs) <
		    RF_CHANNEL_HANDOFF_ROLLBACK_ACQUIRE_MS)
			return;
		g_lastDisc = 0;
		g_lastSessBeacon = 0;
		const bool automatic = !g_rfChHandoffManualImmediate;
		const uint8_t failedTarget = g_rfChHandoffTarget;
		rfChannelGroupAbort();
		if (automatic)
			rfChannelRecoveryAbandonAutomaticAttempt(failedTarget,
								 now);
		return;
	}

	if (g_rfChGroupPhase == RF_GROUP_ROLLBACK_WAIT_SWITCH) {
		if ((uint32_t)(now - g_rfChHandoffPhaseMs) <
		    RF_CHANNEL_HANDOFF_ROLLBACK_QUIET_MS)
			return;
		rfChannelSnapshotReplies(g_rfChGroupParticipants);
		g_sessCh = g_rfChHandoffOld;
		for (int s = 0; s < NSLOT; s++)
			rfLinkQualityResetWindow(s);
		g_linkQualityCheckMs = now;
		g_qosCheckMs = now;
		rfChannelHistorySyncResidence();
		g_rfChHandoffState = RF_CH_ROLLBACK_ACQUIRE;
		g_rfChGroupPhase = RF_GROUP_ROLLBACK_ACQUIRE_OLD;
		g_rfChHandoffPhaseMs = now;
		return;
	}

	if (g_rfChGroupPhase == RF_GROUP_ROLLBACK_ACQUIRE_OLD) {
		if (rfChannelFreshReply(g_rfChGroupParticipants, now)) {
			const bool automatic = !g_rfChHandoffManualImmediate;
			const uint8_t failedTarget = g_rfChHandoffTarget;
			g_rfChHandoffState = RF_CH_IDLE;
			rfChannelGroupReset();
			if (automatic)
				rfChannelRecoveryAbandonAutomaticAttempt(
					failedTarget, now);
			return;
		}
		if ((uint32_t)(now - g_rfChHandoffPhaseMs) <
		    RF_CHANNEL_HANDOFF_ROLLBACK_ACQUIRE_MS)
			return;
		g_lastDisc = 0;
		g_lastSessBeacon = 0;
		const bool automatic = !g_rfChHandoffManualImmediate;
		const uint8_t failedTarget = g_rfChHandoffTarget;
		rfChannelGroupAbort();
		if (automatic)
			rfChannelRecoveryAbandonAutomaticAttempt(failedTarget,
								 now);
	}
}

static void rfChannelHandoffTask()
{
	if (adaptive::engine().move.phase != adaptive::Move::Idle ||
	    !g_rfChGroupActive)
		return;
	rfChannelGroupHandoffTask(millis());
}

// QoS hop is shared across all slots -- we run all connected sessions on the same channel for simplicity.
// The per-slot session ADDRESS is what isolates the controllers from each other; the channel is global.
void rfHopTo(uint8_t newCh)
{
	if (strictSwitchPolling() && newCh == 80)
		return;
	if (newCh == g_sessCh || g_rfChHandoffState != RF_CH_IDLE)
		return;
	if (newCh < 4u || newCh > 80u || (newCh & 1u))
		return;

	unsigned long now = millis();
	uint8_t mask = rfChannelLiveMask(now);
	if (!mask)
		return;

	(void)rfChannelGroupBegin(g_sessCh, newCh, mask, now, false);
}

bool rfRecoveryRequestHop(uint8_t channel)
{
	if (g_channelLock)
		return false;
	if (rfJournalBuilderActive() || rfChannelHistoryPoolIndex(channel) < 0)
		return false;
	if (channel == g_sessCh)
		return true;
	if (g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive)
		return false;
	const unsigned long now = millis();
	const uint8_t liveMask = rfChannelLiveMask(now);
	// Explicit user intent owns the radio over a standalone ambient scan.
	if (g_ambientSurveyRunning)
		rfAmbientSurveyAbort();
	g_ambientSurveyPending = false;
	g_ambientSurveyManual = false;
	g_recoveryCooldownUntilMs = 0;
	g_recoveryFailedTargetMask &= ~rfRecoveryTargetBit(channel);
	if (g_recoveryLastFailedTarget == channel)
		g_recoveryLastFailedTarget = 0;
	g_recoveryRequestedThisResidence = false;
	g_channelRecoveryDecidedThisResidence = true;
	// With no live controller there is nobody to coordinate via E4. Retune
	// the puck/session directly so the next controller is advertised the
	// newly selected channel. Live cohorts keep the neutral-gated path.
	if (!liveMask)
		return rfChannelRetuneNoControllers(channel, now);
	if (!rfChannelRecoverySetTarget(channel))
		return false;
	rfChannelRecoveryRequest(true);
	return g_rfChGroupActive && g_rfChHandoffTarget == channel &&
	       !g_rfChHandoffManualImmediate;
}
