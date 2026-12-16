#include "adaptive_map.h"
#pragma once

static void rfJournalBuilderResetChannel(uint8_t index)
{
	if (index >= RF_CHANNEL_HISTORY_POOL_COUNT)
		return;
	g_rfJournalBuilderWorstPermille[index] = 1000u;
	g_rfJournalBuilderMeanSumPermille[index] = 0;
	g_rfJournalBuilderValidWindows[index] = 0;
	g_rfJournalBuilderBadWindows[index] = 0;
}

static void rfJournalBuilderResetAll()
{
	for (uint8_t i = 0; i < RF_CHANNEL_HISTORY_POOL_COUNT; i++)
		rfJournalBuilderResetChannel(i);
	g_rfJournalBuilderIndex = 0;
	g_rfJournalBuilderChannel = 0;
	g_rfJournalBuilderBestChannel = 0;
	g_rfJournalBuilderFailure = RF_JOURNAL_BUILDER_FAIL_NONE;
	g_rfJournalBuilderHopAttempts = 0;
	g_rfJournalBuilderPromoted = false;
	g_rfJournalBuilderCancelRequested = false;
	g_rfJournalBuilderIdleValueValidMask = 0;
	memset(g_rfJournalBuilderIdleValueSeconds, 0,
	       sizeof g_rfJournalBuilderIdleValueSeconds);
	g_rfJournalBuilderIdleQueryStartedMs = 0;
	memset(g_rfJournalBuilderIdleLastQueryMs, 0,
	       sizeof g_rfJournalBuilderIdleLastQueryMs);
	g_rfJournalBuilderIdleLastPulseMs = 0;
	g_rfJournalBuilderSurveyStarted = false;
}

static void rfJournalBuilderSetPhase(uint8_t phase, unsigned long now)
{
	g_rfJournalBuilderPhase = phase;
	g_rfJournalBuilderPhaseMs = now;
}

static void rfJournalBuilderObserveWindow(uint8_t ch, uint16_t worstPermille,
					  uint16_t meanPermille, bool valid)
{
	if (g_rfJournalBuilderPhase != RF_JOURNAL_BUILDER_MEASURING ||
	    g_rfJournalBuilderIndex >= RF_CHANNEL_HISTORY_POOL_COUNT ||
	    ch != g_rfJournalBuilderChannel || !valid)
		return;
	const uint8_t i = g_rfJournalBuilderIndex;
	if (g_rfJournalBuilderValidWindows[i] >= RF_JOURNAL_BUILDER_WINDOWS)
		return;
	if (worstPermille < g_rfJournalBuilderWorstPermille[i])
		g_rfJournalBuilderWorstPermille[i] = worstPermille;
	g_rfJournalBuilderMeanSumPermille[i] += meanPermille;
	g_rfJournalBuilderValidWindows[i]++;
	if (worstPermille < RF_CHANNEL_HISTORY_BAD_PERMILLE &&
	    g_rfJournalBuilderBadWindows[i] != 0xFFu)
		g_rfJournalBuilderBadWindows[i]++;
}

static void rfJournalBuilderMarkHopFailure(uint8_t index)
{
	if (index >= RF_CHANNEL_HISTORY_POOL_COUNT)
		return;
	g_rfJournalBuilderWorstPermille[index] = 0;
	g_rfJournalBuilderMeanSumPermille[index] = 0;
	g_rfJournalBuilderValidWindows[index] = 1;
	g_rfJournalBuilderBadWindows[index] = 10;
}

static uint8_t rfJournalBuilderSelectBest()
{
	int best = -1;
	for (uint8_t i = 0; i < RF_CHANNEL_HISTORY_POOL_COUNT; i++) {
		if (g_rfJournalBuilderValidWindows[i] <
		    RF_JOURNAL_BUILDER_WINDOWS)
			continue;
		const uint16_t worst = g_rfJournalBuilderWorstPermille[i];
		const uint16_t mean =
			(uint16_t)(g_rfJournalBuilderMeanSumPermille[i] /
				   g_rfJournalBuilderValidWindows[i]);
		if (best < 0) {
			best = i;
			continue;
		}
		const uint16_t bestWorst =
			g_rfJournalBuilderWorstPermille[best];
		const uint16_t bestMean =
			(uint16_t)(g_rfJournalBuilderMeanSumPermille[best] /
				   g_rfJournalBuilderValidWindows[best]);
		if (worst > bestWorst ||
		    (worst == bestWorst && mean > bestMean) ||
		    (worst == bestWorst && mean == bestMean &&
		     g_rfJournalBuilderBadWindows[i] <
			     g_rfJournalBuilderBadWindows[best]) ||
		    (worst == bestWorst && mean == bestMean &&
		     g_rfJournalBuilderBadWindows[i] ==
			     g_rfJournalBuilderBadWindows[best] &&
		     g_ambientStableValid &&
		     g_ambientStableRssi[i] > g_ambientStableRssi[best]))
			best = i;
	}
	return best < 0 ? 0u : g_recoveryChannelPool[best];
}

static bool rfJournalBuilderPromoteAndStartWrite(unsigned long now)
{
	if (g_rfJournalBuilderPromoted)
		return true;
	if (g_channelJournalJobActive || g_channelJournalFreeSlot < 0)
		return false;

	uint8_t order = g_channelHistoryPersistentOrderCounter;
	for (uint8_t i = 0; i < RF_CHANNEL_HISTORY_POOL_COUNT; i++) {
		const uint8_t windows = g_rfJournalBuilderValidWindows[i];
		if (!windows)
			return false;
		const uint16_t worst = g_rfJournalBuilderWorstPermille[i];
		const uint16_t mean =
			(uint16_t)(g_rfJournalBuilderMeanSumPermille[i] /
				   windows);
		g_channelHistoryPersistentWorstPct[i] =
			(uint8_t)(worst > 1000u ? 100u : worst / 10u);
		g_channelHistoryPersistentMeanPct[i] =
			(uint8_t)(mean > 1000u ? 100u : mean / 10u);
		g_channelHistoryPersistentTrials[i] = windows;
		g_channelHistoryPersistentConfidence[i] =
			(uint8_t)((windows / 4u) > 15u ? 15u : windows / 4u);
		g_channelHistoryPersistentPenalty[i] =
			g_rfJournalBuilderBadWindows[i] > 10u ?
				10u :
				g_rfJournalBuilderBadWindows[i];
		order++;
		g_channelHistoryPersistentRecentOrder[i] = order;
	}
	g_channelHistoryPersistentOrderCounter = order;
	g_channelHistoryPersistentDirty = true;
	g_channelHistoryPersistentGeneration++;
	g_rfJournalBuilderPromoted = true;
	g_channelHistoryResidenceChannel = 0xFFu;
	g_channelHistoryResidenceOutcomeRecorded = false;
	if (!rfChannelJournalStartWrite())
		return false;
	return true;
}

static bool rfChannelRetuneNoControllers(uint8_t channel, unsigned long now)
{
	if (g_channelLock)
		return false;
	if ((rfChannelHistoryPoolIndex(channel) < 0 &&
	     !(strictSwitchPolling() && adaptive::primary(channel))) ||
	    rfChannelLiveMask(now) || g_rfChHandoffState != RF_CH_IDLE ||
	    g_rfChGroupActive)
		return false;
	if (channel == g_sessCh)
		return true;
	g_sessCh = channel;
	g_rfCh = channel;
	g_lastSessBeacon = 0;
	g_lastDisc = 0;
	g_lastChannelHopMs = now;
	g_qosLastHopMs = now;
	g_linkQualityCheckMs = now;
	g_qosCheckMs = now;
	for (int s = 0; s < NSLOT; s++) {
		rfLinkQualityResetWindow(s);
		g_linkQualityBadStreak[s] = 0;
	}
	rfChannelRecoverySyncResidence();
	(void)rfChannelRecoverySetTarget(0u);
	rfChannelEvidenceSyncResidence();
	rfChannelHistorySyncResidence();
	rfConfig(channel);
	return true;
}

static bool rfJournalBuilderImmediateHop(uint8_t channel)
{
	if (rfChannelHistoryPoolIndex(channel) < 0)
		return false;
	if (channel == g_sessCh || g_rfChHandoffState != RF_CH_IDLE ||
	    g_rfChGroupActive)
		return channel == g_sessCh;
	const unsigned long now = millis();
	const uint8_t mask = rfChannelLiveMask(now);
	if (!mask)
		return rfChannelRetuneNoControllers(channel, now);
	return rfChannelGroupBegin(g_sessCh, channel, mask, now, true);
}

static bool rfJournalBuilderIdleQueryComplete()
{
	return (g_rfJournalBuilderIdleValueValidMask &
		g_rfJournalBuilderParticipants) ==
	       g_rfJournalBuilderParticipants;
}

static bool rfJournalBuilderIdleQueueRead(uint8_t slot)
{
	const uint8_t setting = RF_JOURNAL_BUILDER_IDLE_SETTING;
	return relayEnqueue(IBEX_CMD_GET_SETTINGS_VALUES, &setting, 1u, false,
			    slot, true);
}

static bool rfJournalBuilderIdleQueueWrite(uint8_t slot, uint16_t value)
{
	const uint8_t payload[3] = {
		RF_JOURNAL_BUILDER_IDLE_SETTING,
		(uint8_t)value,
		(uint8_t)(value >> 8),
	};
	return relayEnqueue(IBEX_CMD_SET_SETTINGS_VALUES, payload,
			    sizeof payload, false, slot);
}

static void rfJournalBuilderIdlePulse(uint8_t mask, unsigned long now)
{
	for (uint8_t slot = 0; slot < NSLOT; slot++) {
		const uint8_t bit = (uint8_t)(1u << slot);
		if (!(mask & bit) ||
		    !(g_rfJournalBuilderIdleValueValidMask & bit))
			continue;
		const uint16_t original =
			g_rfJournalBuilderIdleValueSeconds[slot];
		// Zero disables inactivity sleep, so that controller needs no pulse.
		if (!original)
			continue;
		// Hardware validation showed that a same-value write does not reset
		// inactivity. Force a one-second transition, then immediately restore
		// the captured timeout; decrement only for unusually large values.
		const uint16_t pulse = original < 32767u ?
					       (uint16_t)(original + 1u) :
					       (uint16_t)(original - 1u);
		for (uint8_t i = 0; i < RF_JOURNAL_BUILDER_IDLE_WRITE_REPS; i++)
			(void)rfJournalBuilderIdleQueueWrite(slot, pulse);
		for (uint8_t i = 0; i < RF_JOURNAL_BUILDER_IDLE_WRITE_REPS; i++)
			(void)rfJournalBuilderIdleQueueWrite(slot, original);
	}
	g_rfJournalBuilderIdleLastPulseMs = now ? now : 1u;
}

static void rfJournalBuilderIdleCapture(uint8_t slot, const uint8_t *response,
					uint8_t responseLen)
{
	if (!rfJournalBuilderActive() || slot >= NSLOT || responseLen < 5u ||
	    !(g_rfJournalBuilderParticipants & (uint8_t)(1u << slot)) ||
	    !g_rfJournalBuilderIdleLastQueryMs[slot] ||
	    response[0] != IBEX_CMD_GET_SETTINGS_VALUES || response[1] < 3u ||
	    response[2] != RF_JOURNAL_BUILDER_IDLE_SETTING)
		return;
	const uint8_t bit = (uint8_t)(1u << slot);
	if (g_rfJournalBuilderIdleValueValidMask & bit)
		return;
	g_rfJournalBuilderIdleValueSeconds[slot] = (uint16_t)response[3] |
						   ((uint16_t)response[4] << 8);
	g_rfJournalBuilderIdleValueValidMask |= bit;
}

static bool rfJournalBuilderIdlePrepare(unsigned long now)
{
	if (rfJournalBuilderIdleQueryComplete())
		return true;
	if (!g_rfJournalBuilderIdleQueryStartedMs)
		g_rfJournalBuilderIdleQueryStartedMs = now ? now : 1u;
	if ((uint32_t)(now - g_rfJournalBuilderIdleQueryStartedMs) >=
	    RF_JOURNAL_BUILDER_IDLE_QUERY_TIMEOUT_MS) {
		g_rfJournalBuilderFailure =
			RF_JOURNAL_BUILDER_FAIL_IDLE_TIMEOUT_QUERY;
		rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_FAILED, now);
		return false;
	}
	for (uint8_t slot = 0; slot < NSLOT; slot++) {
		const uint8_t bit = (uint8_t)(1u << slot);
		if (!(g_rfJournalBuilderParticipants & bit) ||
		    (g_rfJournalBuilderIdleValueValidMask & bit))
			continue;
		if (!g_rfJournalBuilderIdleLastQueryMs[slot] ||
		    (uint32_t)(now - g_rfJournalBuilderIdleLastQueryMs[slot]) >=
			    RF_JOURNAL_BUILDER_IDLE_QUERY_RETRY_MS) {
			if (rfJournalBuilderIdleQueueRead(slot))
				g_rfJournalBuilderIdleLastQueryMs[slot] =
					now ? now : 1u;
		}
	}
	return false;
}

bool rfRecoveryRequestJournalBuilder()
{
	if (g_channelLock)
		return false;
	const unsigned long now = millis();
	rfChannelHistoryEnsureLoaded();
	// WebUSB status can lag a successful start request. Treat a duplicate Start
	// while this Builder already owns the workflow as an idempotent success
	// instead of converting the in-progress run into a false BUSY failure.
	if (rfJournalBuilderActive())
		return true;

	// An explicit Builder request may supersede only an automatic recovery
	// that is still waiting for its activity/neutral admission proof. No E4
	// authorization has been sent and the session channel has not changed in
	// RF_GROUP_HOP_PENDING, so aborting that automatic request is safe. Never
	// preempt a manual hop or any handoff that has advanced past authorization.
	if (g_rfChGroupActive && g_rfChGroupPhase == RF_GROUP_HOP_PENDING &&
	    !g_rfChHandoffManualImmediate)
		rfChannelGroupAbort();

	if (g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive) {
		g_rfJournalBuilderPhase = RF_JOURNAL_BUILDER_FAILED;
		g_rfJournalBuilderFailure = RF_JOURNAL_BUILDER_FAIL_BUSY;
		return false;
	}
	// Builder requires a live cohort, while an unsafe passive journal job only
	// resumes after that cohort disappears. Resolve that otherwise-impossible
	// admission state by finishing the already-started append record here.
	if (g_channelJournalJobActive)
		rfChannelJournalDrainBuilderWrite(now);
	if (g_channelJournalJobActive) {
		g_rfJournalBuilderPhase = RF_JOURNAL_BUILDER_FAILED;
		g_rfJournalBuilderFailure =
			RF_JOURNAL_BUILDER_FAIL_JOURNAL_WRITE_BUSY;
		return false;
	}
	const uint8_t liveMask = rfChannelLiveMask(now);
	if (!liveMask) {
		g_rfJournalBuilderPhase = RF_JOURNAL_BUILDER_FAILED;
		g_rfJournalBuilderFailure =
			RF_JOURNAL_BUILDER_FAIL_NO_CONTROLLERS;
		return false;
	}
	if (g_channelJournalFreeSlot < 0) {
		g_rfJournalBuilderPhase = RF_JOURNAL_BUILDER_FAILED;
		g_rfJournalBuilderFailure =
			RF_JOURNAL_BUILDER_FAIL_JOURNAL_FULL;
		return false;
	}

	if (g_ambientSurveyRunning)
		rfAmbientSurveyAbort();
	g_ambientSurveyPending = false;
	g_ambientSurveyManual = false;
	g_ambientSurveyFailure = RF_AMBIENT_SURVEY_FAIL_NONE;
	g_ambientSurveyFailureChannel = 0;
	rfJournalBuilderResetAll();
	g_rfJournalBuilderParticipants = liveMask;
	g_rfJournalBuilderOriginChannel = g_sessCh;
	g_rfJournalBuilderSurveyGeneration = g_ambientSurveyGeneration;
	g_rfJournalBuilderCohortStableMs = now;
	g_rfJournalBuilderIdleQueryStartedMs = now ? now : 1u;
	rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_SURVEY, now);
	// Capture every participant's own setting 50 before the survey starts.
	// The first +1 -> original pulse then refreshes inactivity immediately.
	(void)rfChannelRecoverySetTarget(0u);
	rfJournalBuilderResetQualityWindows();
	return true;
}

void rfRecoveryCancelJournalBuilder()
{
	if (!rfJournalBuilderActive() ||
	    g_rfJournalBuilderPhase == RF_JOURNAL_BUILDER_SAVING)
		return;
	g_rfJournalBuilderCancelRequested = true;
}

static void rfJournalBuilderFinishCanceled(unsigned long now)
{
	if (g_sessCh != g_rfJournalBuilderOriginChannel) {
		if (g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive)
			return;
		if (!rfJournalBuilderImmediateHop(
			    g_rfJournalBuilderOriginChannel))
			return;
		if (g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive)
			return;
		if (g_sessCh != g_rfJournalBuilderOriginChannel)
			return;
	}
	g_rfJournalBuilderCancelRequested = false;
	g_rfJournalBuilderParticipants = 0;
	g_rfJournalBuilderChannel = 0;
	rfJournalBuilderResetQualityWindows();
	rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_CANCELED, now);
}

static void rfJournalBuilderTask()
{
	const unsigned long now = millis();
	if (!rfJournalBuilderActive())
		return;

	if (g_rfJournalBuilderCancelRequested) {
		rfJournalBuilderFinishCanceled(now);
		return;
	}

	const uint8_t liveMask = rfChannelLiveMask(now);
	if (g_rfJournalBuilderPhase != RF_JOURNAL_BUILDER_SAVING &&
	    liveMask != g_rfJournalBuilderParticipants) {
		if (g_rfJournalBuilderPhase != RF_JOURNAL_BUILDER_PAUSED) {
			g_rfJournalBuilderResumePhase =
				g_rfJournalBuilderPhase ==
						RF_JOURNAL_BUILDER_SURVEY ?
					RF_JOURNAL_BUILDER_SURVEY :
					RF_JOURNAL_BUILDER_HOPPING;
			if (g_rfJournalBuilderIndex <
			    RF_CHANNEL_HISTORY_POOL_COUNT)
				rfJournalBuilderResetChannel(
					g_rfJournalBuilderIndex);
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_PAUSED,
						 now);
			g_rfJournalBuilderCohortStableMs = 0;
			rfJournalBuilderResetQualityWindows();
		}
		if (g_rfJournalBuilderIdleValueValidMask &&
		    (!g_rfJournalBuilderIdleLastPulseMs ||
		     (uint32_t)(now - g_rfJournalBuilderIdleLastPulseMs) >=
			     RF_JOURNAL_BUILDER_IDLE_PULSE_INTERVAL_MS))
			rfJournalBuilderIdlePulse(
				(uint8_t)(liveMask &
					  g_rfJournalBuilderParticipants),
				now);
		return;
	}
	if (g_rfJournalBuilderPhase == RF_JOURNAL_BUILDER_PAUSED) {
		if (!g_rfJournalBuilderCohortStableMs)
			g_rfJournalBuilderCohortStableMs = now;
		if ((uint32_t)(now - g_rfJournalBuilderCohortStableMs) <
		    RF_JOURNAL_BUILDER_RECONNECT_STABLE_MS)
			return;
		if (g_rfJournalBuilderResumePhase ==
			    RF_JOURNAL_BUILDER_SURVEY &&
		    !rfJournalBuilderIdleQueryComplete())
			g_rfJournalBuilderIdleQueryStartedMs = now ? now : 1u;
		if (g_rfJournalBuilderIdleValueValidMask)
			rfJournalBuilderIdlePulse(
				g_rfJournalBuilderParticipants, now);
		rfJournalBuilderSetPhase(g_rfJournalBuilderResumePhase, now);
		g_rfJournalBuilderHopAttempts = 0;
		rfJournalBuilderResetQualityWindows();
		return;
	}

	switch (g_rfJournalBuilderPhase) {
	case RF_JOURNAL_BUILDER_SURVEY:
		if (g_rfJournalBuilderSurveyStarted &&
		    g_ambientSurveyFailure != RF_AMBIENT_SURVEY_FAIL_NONE) {
			g_rfJournalBuilderFailure =
				RF_JOURNAL_BUILDER_FAIL_AMBIENT_SURVEY;
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_FAILED,
						 now);
			return;
		}
		if (!rfJournalBuilderIdleQueryComplete()) {
			(void)rfJournalBuilderIdlePrepare(now);
			return;
		}
		if (!g_rfJournalBuilderSurveyStarted) {
			rfJournalBuilderIdlePulse(
				g_rfJournalBuilderParticipants, now);
			g_rfJournalBuilderSurveyGeneration =
				g_ambientSurveyGeneration;
			g_rfJournalBuilderSurveyStarted = true;
			rfJournalBuilderRequestAmbientSurvey();
			return;
		}
		if (g_ambientSurveyGeneration !=
			    g_rfJournalBuilderSurveyGeneration &&
		    !g_ambientSurveyRunning && !g_ambientSurveyPending &&
		    !g_ambientSurveyManual) {
			g_rfJournalBuilderIndex = 0;
			g_rfJournalBuilderChannel = g_recoveryChannelPool[0];
			g_rfJournalBuilderHopAttempts = 0;
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_HOPPING,
						 now);
			return;
		}
		if (!g_ambientSurveyRunning && !g_ambientSurveyPending &&
		    !g_ambientSurveyManual)
			rfJournalBuilderRequestAmbientSurvey();
		return;

	case RF_JOURNAL_BUILDER_HOPPING: {
		if (g_rfJournalBuilderIndex >= RF_CHANNEL_HISTORY_POOL_COUNT) {
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_SELECTING,
						 now);
			return;
		}
		const uint8_t target =
			g_recoveryChannelPool[g_rfJournalBuilderIndex];
		g_rfJournalBuilderChannel = target;
		if (g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive)
			return;
		if (g_sessCh == target) {
			rfJournalBuilderResetChannel(g_rfJournalBuilderIndex);
			rfJournalBuilderResetQualityWindows();
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_SETTLING,
						 now);
			return;
		}
		if (g_rfJournalBuilderHopAttempts >=
		    RF_JOURNAL_BUILDER_HOP_ATTEMPTS) {
			rfJournalBuilderMarkHopFailure(g_rfJournalBuilderIndex);
			rfJournalBuilderIdlePulse(
				g_rfJournalBuilderParticipants, now);
			hapticRfJournalBuilderTick(
				g_rfJournalBuilderParticipants);
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_BETWEEN,
						 now);
			return;
		}
		g_rfJournalBuilderHopAttempts++;
		(void)rfJournalBuilderImmediateHop(target);
		return;
	}

	case RF_JOURNAL_BUILDER_SETTLING:
		if ((uint32_t)(now - g_rfJournalBuilderPhaseMs) <
		    RF_JOURNAL_BUILDER_SETTLE_MS)
			return;
		rfJournalBuilderResetQualityWindows();
		rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_MEASURING, now);
		return;

	case RF_JOURNAL_BUILDER_MEASURING:
		if (g_rfJournalBuilderValidWindows[g_rfJournalBuilderIndex] <
		    RF_JOURNAL_BUILDER_WINDOWS)
			return;
		rfJournalBuilderIdlePulse(g_rfJournalBuilderParticipants, now);
		hapticRfJournalBuilderTick(g_rfJournalBuilderParticipants);
		rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_BETWEEN, now);
		return;

	case RF_JOURNAL_BUILDER_BETWEEN:
		rfJournalBuilderResetQualityWindows();
		if ((uint32_t)(now - g_rfJournalBuilderPhaseMs) <
		    RF_JOURNAL_BUILDER_BETWEEN_MS)
			return;
		g_rfJournalBuilderIndex++;
		g_rfJournalBuilderHopAttempts = 0;
		if (g_rfJournalBuilderIndex >= RF_CHANNEL_HISTORY_POOL_COUNT)
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_SELECTING,
						 now);
		else {
			g_rfJournalBuilderChannel =
				g_recoveryChannelPool[g_rfJournalBuilderIndex];
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_HOPPING,
						 now);
		}
		return;

	case RF_JOURNAL_BUILDER_SELECTING:
		g_rfJournalBuilderBestChannel = rfJournalBuilderSelectBest();
		if (!g_rfJournalBuilderBestChannel) {
			g_rfJournalBuilderFailure =
				RF_JOURNAL_BUILDER_FAIL_NO_VALID_CHANNEL;
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_FAILED,
						 now);
			return;
		}
		g_rfJournalBuilderChannel = g_rfJournalBuilderBestChannel;
		g_rfJournalBuilderHopAttempts = 0;
		rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_FINAL_HOP, now);
		return;

	case RF_JOURNAL_BUILDER_FINAL_HOP:
		if (g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive)
			return;
		if (g_sessCh == g_rfJournalBuilderBestChannel) {
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_SAVING,
						 now);
			return;
		}
		if (g_rfJournalBuilderHopAttempts >=
		    RF_JOURNAL_BUILDER_HOP_ATTEMPTS) {
			g_rfJournalBuilderFailure =
				RF_JOURNAL_BUILDER_FAIL_FINAL_HOP;
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_FAILED,
						 now);
			return;
		}
		g_rfJournalBuilderHopAttempts++;
		(void)rfJournalBuilderImmediateHop(
			g_rfJournalBuilderBestChannel);
		return;

	case RF_JOURNAL_BUILDER_SAVING:
		if (!g_rfJournalBuilderPromoted &&
		    !rfJournalBuilderPromoteAndStartWrite(now)) {
			g_rfJournalBuilderFailure =
				RF_JOURNAL_BUILDER_FAIL_SAVE;
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_FAILED,
						 now);
			return;
		}
		rfChannelJournalDrainBuilderWrite(now);
		if (g_rfJournalBuilderPromoted && !g_channelJournalJobActive &&
		    g_channelHistoryPersistentDirty) {
			g_rfJournalBuilderFailure =
				RF_JOURNAL_BUILDER_FAIL_SAVE;
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_FAILED,
						 now);
			return;
		}
		if (!g_channelJournalJobActive &&
		    !g_channelHistoryPersistentDirty) {
			if (!saveRfStartupLastGoodChannel(
				    g_rfJournalBuilderBestChannel)) {
				g_rfJournalBuilderFailure =
					RF_JOURNAL_BUILDER_FAIL_STARTUP_SAVE;
				rfJournalBuilderSetPhase(
					RF_JOURNAL_BUILDER_FAILED, now);
				return;
			}
			g_rfJournalBuilderParticipants = 0;
			g_rfJournalBuilderChannel =
				g_rfJournalBuilderBestChannel;
			rfJournalBuilderResetQualityWindows();
			rfJournalBuilderSetPhase(RF_JOURNAL_BUILDER_COMPLETE,
						 now);
		}
		return;

	default:
		return;
	}
}
