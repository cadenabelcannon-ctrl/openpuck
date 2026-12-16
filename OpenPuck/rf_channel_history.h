#pragma once

static uint8_t rfChannelHistoryDesignation(uint8_t index)
{
	if (index >= RF_CHANNEL_HISTORY_POOL_COUNT ||
	    !g_channelHistoryPersistentTrials[index])
		return RF_CHANNEL_UNEXPLORED;
	if (g_channelHistoryPersistentWorstPct[index] >= 80u &&
	    g_channelHistoryPersistentConfidence[index] >
		    g_channelHistoryPersistentPenalty[index])
		return RF_CHANNEL_GOOD;
	if (g_channelHistoryPersistentWorstPct[index] < 55u ||
	    g_channelHistoryPersistentPenalty[index] >
		    g_channelHistoryPersistentConfidence[index])
		return RF_CHANNEL_POOR;
	return RF_CHANNEL_MIXED;
}

static uint8_t rfChannelHistorySelectGoodPrior(uint8_t current)
{
	uint8_t best = 0;
	for (uint8_t i = 0; i < RF_CHANNEL_HISTORY_POOL_COUNT; i++) {
		const uint8_t ch = g_recoveryChannelPool[i];
		if (rfRecoveryTargetFailed(ch))
			continue;
		if (ch == current ||
		    rfChannelHistoryDesignation(i) != RF_CHANNEL_GOOD)
			continue;
		if (!best) {
			best = ch;
			continue;
		}
		const int bi = rfChannelHistoryPoolIndex(best);
		if (g_channelHistoryPersistentWorstPct[i] >
			    g_channelHistoryPersistentWorstPct[bi] ||
		    (g_channelHistoryPersistentWorstPct[i] ==
			     g_channelHistoryPersistentWorstPct[bi] &&
		     g_channelHistoryPersistentMeanPct[i] >
			     g_channelHistoryPersistentMeanPct[bi]) ||
		    (g_channelHistoryPersistentWorstPct[i] ==
			     g_channelHistoryPersistentWorstPct[bi] &&
		     g_channelHistoryPersistentMeanPct[i] ==
			     g_channelHistoryPersistentMeanPct[bi] &&
		     g_channelHistoryPersistentConfidence[i] >
			     g_channelHistoryPersistentConfidence[bi]))
			best = ch;
	}
	return best;
}

static uint8_t rfChannelHistorySelectUnexplored(uint8_t current)
{
	int best = -1;
	for (uint8_t step = 0; step < RF_CHANNEL_HISTORY_POOL_COUNT; step++) {
		const uint8_t i = (uint8_t)((g_hopIdx + step) %
					    RF_CHANNEL_HISTORY_POOL_COUNT);
		if (g_recoveryChannelPool[i] == current ||
		    rfRecoveryTargetFailed(g_recoveryChannelPool[i]) ||
		    g_channelHistoryPersistentTrials[i])
			continue;
		if (best < 0 ||
		    (g_ambientStableValid && g_ambientStableRssi[i] &&
		     (!g_ambientStableRssi[best] ||
		      g_ambientStableRssi[i] > g_ambientStableRssi[best])))
			best = i;
	}
	if (best < 0)
		return 0;
	g_hopIdx = (uint8_t)((best + 1) % RF_CHANNEL_HISTORY_POOL_COUNT);
	return g_recoveryChannelPool[best];
}

static uint8_t
rfChannelHistorySelectBestRemaining(uint8_t current,
				    uint16_t currentWorstPermille)
{
	int best = -1;
	for (uint8_t i = 0; i < RF_CHANNEL_HISTORY_POOL_COUNT; i++) {
		if (g_recoveryChannelPool[i] == current ||
		    rfRecoveryTargetFailed(g_recoveryChannelPool[i]) ||
		    !g_channelHistoryPersistentTrials[i])
			continue;
		const uint16_t priorWorst =
			(uint16_t)g_channelHistoryPersistentWorstPct[i] * 10u;
		if (priorWorst <
		    (uint16_t)(currentWorstPermille +
			       RF_CHANNEL_RECOVERY_MIN_IMPROVEMENT_PERMILLE))
			continue;
		if (best < 0 ||
		    g_channelHistoryPersistentWorstPct[i] >
			    g_channelHistoryPersistentWorstPct[best] ||
		    (g_channelHistoryPersistentWorstPct[i] ==
			     g_channelHistoryPersistentWorstPct[best] &&
		     g_channelHistoryPersistentPenalty[i] <
			     g_channelHistoryPersistentPenalty[best]))
			best = i;
	}
	return best < 0 ? 0 : g_recoveryChannelPool[best];
}

static uint8_t rfRecoveryHandoffPhase()
{
	if (!g_rfChGroupActive)
		return RF_RECOVERY_HANDOFF_IDLE;
	switch (g_rfChGroupPhase) {
	case RF_GROUP_HOP_PENDING:
		return g_rfChHandoffManualImmediate ?
			       RF_RECOVERY_HANDOFF_AUTHORIZE :
			       RF_RECOVERY_HANDOFF_WAIT_NEUTRAL;
	case RF_GROUP_AUTHORIZED_WAIT_SWITCH:
		return RF_RECOVERY_HANDOFF_SWITCH;
	case RF_GROUP_TARGET_ACQUIRE:
		return RF_RECOVERY_HANDOFF_ACQUIRE_TARGET;
	case RF_GROUP_PARTIAL_WAIT_ROLLBACK:
		return RF_RECOVERY_HANDOFF_RECONCILE;
	case RF_GROUP_ROLLBACK_WAIT_SWITCH:
		return RF_RECOVERY_HANDOFF_ROLLBACK_SWITCH;
	case RF_GROUP_PARTIAL_ACQUIRE_OLD:
	case RF_GROUP_ROLLBACK_ACQUIRE_OLD:
		return RF_RECOVERY_HANDOFF_ACQUIRE_OLD;
	default:
		return RF_RECOVERY_HANDOFF_IDLE;
	}
}

void rfRecoveryStatusSnapshot(RfRecoveryStatus *status)
{
	if (!status)
		return;
	memset(status, 0, sizeof *status);
	status->version = 1;
	if (g_ambientSurveyRunning)
		status->flags |= 0x01u;
	if (g_ambientSurveyPending)
		status->flags |= 0x02u;
	if (g_ambientStableValid)
		status->flags |= 0x04u;
	if (rfChannelLiveMask(millis()))
		status->flags |= 0x08u;
	if (g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive)
		status->flags |= 0x10u;
	if (g_channelHistoryPersistentLoaded)
		status->flags |= 0x20u;
	if (g_channelHistoryPersistentDirty)
		status->flags |= 0x40u;
	if (g_channelJournalLiveWriteUnsafe)
		status->flags |= 0x80u;
	status->currentChannel = g_sessCh;
	status->targetChannel =
		(g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive) ?
			g_rfChHandoffTarget :
			g_recoveryTargetChannel;
	status->startupChannel =
		g_rfStartupLastGoodChannel ? g_rfStartupLastGoodChannel : 18u;
	status->channelCount = RF_CHANNEL_HISTORY_POOL_COUNT;
	status->journalWrites = g_channelHistoryPersistentWrites;
	status->ambientGeneration = g_ambientSurveyGeneration;
	status->ambientSurveyChannel =
		g_ambientSurveyRunning ? g_ambientSurveyChannel : 0u;
	status->journalSequence = g_channelJournalSequence;
	status->handoffPhase = rfRecoveryHandoffPhase();
	status->handoffOldChannel = g_rfChHandoffOld;
	if (status->handoffPhase != RF_RECOVERY_HANDOFF_IDLE)
		status->handoffElapsedMs = g_rfChHandoffTelemetryElapsedMs;
	status->journalBuilderPhase = g_rfJournalBuilderPhase;
	status->journalBuilderIndex = g_rfJournalBuilderIndex;
	status->journalBuilderChannel = g_rfJournalBuilderChannel;
	status->journalBuilderProgress =
		g_rfJournalBuilderIndex < RF_CHANNEL_HISTORY_POOL_COUNT ?
			g_rfJournalBuilderValidWindows[g_rfJournalBuilderIndex] :
			0u;
	status->journalBuilderParticipantMask = g_rfJournalBuilderParticipants;
	status->journalBuilderBestChannel = g_rfJournalBuilderBestChannel;
	status->journalBuilderFailure = g_rfJournalBuilderFailure;
	status->handoffWaitReason = g_rfChHandoffWaitReason;
	status->handoffNeutralMs = g_rfChHandoffNeutralMs;
	const unsigned long statusNow = millis();
	if (rfChannelRecoveryCooldownActive(statusNow)) {
		const uint32_t remaining =
			(uint32_t)(g_recoveryCooldownUntilMs - statusNow);
		const uint32_t seconds = (remaining + 999u) / 1000u;
		status->recoveryCooldownSeconds =
			seconds > 0xFFu ? 0xFFu : (uint8_t)seconds;
	}
	status->recoveryFailedTarget = g_recoveryLastFailedTarget;
	status->ambientSurveyRetry = g_ambientSurveySampleRetry;
	status->ambientSurveyFailure = g_ambientSurveyFailure;
	status->ambientSurveyFailureChannel = g_ambientSurveyFailureChannel;
	for (uint8_t i = 0; i < RF_CHANNEL_HISTORY_POOL_COUNT; i++) {
		RfChannelStatusEntry &entry = status->channel[i];
		entry.channel = g_recoveryChannelPool[i];
		entry.ambientRssi =
			g_ambientStableValid ? g_ambientStableRssi[i] : 0u;
		entry.designation = rfChannelHistoryDesignation(i);
		entry.worstPct = g_channelHistoryPersistentWorstPct[i];
		entry.meanPct = g_channelHistoryPersistentMeanPct[i];
		entry.confidence = g_channelHistoryPersistentConfidence[i];
		entry.trials = g_channelHistoryPersistentTrials[i];
		entry.penalty = g_channelHistoryPersistentPenalty[i];
		entry.recentOrder = g_channelHistoryPersistentRecentOrder[i];
	}
}
