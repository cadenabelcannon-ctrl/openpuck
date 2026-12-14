#pragma once

static void rfChannelEvidenceClearParticipant(uint8_t slot)
{
	if (slot >= NSLOT)
		return;
	for (unsigned i = 0; i < RF_RECOVERY_CHANNEL_COUNT; i++) {
		g_channelEvidenceGoodCount[slot][i] = 0;
		g_channelEvidenceGoodSum[slot][i] = 0;
		g_channelEvidenceMean[slot][i] = 0;
		g_channelEvidenceLastGoodMs[slot][i] = 0;
	}
}

static void rfChannelRecoveryResetForParticipantChange()
{
	g_channelEvidenceResidenceChannel = g_sessCh;
	g_channelRecoveryDecidedThisResidence = false;
	g_recoveryCooldownUntilMs = 0;
	g_recoveryFailedTargetMask = 0;
	g_recoveryLastFailedTarget = 0;
	g_recoveryRequestedThisResidence = false;
	if (g_rfChHandoffState == RF_CH_IDLE)
		rfChannelRecoverySetTarget(0u);
}

static void rfChannelEvidenceSyncParticipants(uint8_t liveMask)
{
	if (liveMask == g_channelEvidenceParticipantMask)
		return;
	const uint8_t oldMask = g_channelEvidenceParticipantMask;
	const uint8_t changed = (uint8_t)(liveMask ^ oldMask);
	for (uint8_t s = 0; s < NSLOT; s++) {
		const uint8_t bit = (uint8_t)(1u << s);
		if (changed & bit)
			rfChannelEvidenceClearParticipant(s);
	}
	g_channelEvidenceParticipantMask = liveMask;
	rfChannelRecoveryResetForParticipantChange();
}

static void rfChannelEvidenceSyncResidence()
{
	if (g_channelEvidenceResidenceChannel == g_sessCh)
		return;
	g_channelEvidenceResidenceChannel = g_sessCh;
	g_channelRecoveryDecidedThisResidence = false;
	// QoS bad-window streaks are residence-local evidence. Never let a prior
	// channel contribute bad windows toward recovery on the newly selected one.
	for (int s = 0; s < NSLOT; s++)
		g_linkQualityBadStreak[s] = 0;
}

static void rfChannelEvidenceObserve(uint8_t slot, uint8_t ch,
				     uint16_t successPermille, bool valid,
				     uint32_t now)
{
	if (slot >= NSLOT || !valid)
		return;
	const int idx = rfRecoveryChannelIndex(ch);
	if (idx < 0)
		return;
	if (successPermille < RF_CHANNEL_EVIDENCE_MIN_SUCCESS_PERMILLE) {
		g_channelEvidenceGoodCount[slot][idx] = 0;
		g_channelEvidenceGoodSum[slot][idx] = 0;
		g_channelEvidenceMean[slot][idx] = 0;
		g_channelEvidenceLastGoodMs[slot][idx] = 0;
		return;
	}
	if (g_channelEvidenceGoodCount[slot][idx] <
	    RF_CHANNEL_EVIDENCE_WINDOWS) {
		g_channelEvidenceGoodCount[slot][idx]++;
		g_channelEvidenceGoodSum[slot][idx] += successPermille;
		g_channelEvidenceMean[slot][idx] =
			(uint16_t)(g_channelEvidenceGoodSum[slot][idx] /
				   g_channelEvidenceGoodCount[slot][idx]);
	} else {
		g_channelEvidenceMean[slot][idx] =
			(uint16_t)(((uint32_t)g_channelEvidenceMean[slot][idx] *
					    4u +
				    successPermille) /
				   5u);
	}
	g_channelEvidenceLastGoodMs[slot][idx] = now;
}

static uint8_t rfCohortSelectRecoveryChannel(uint8_t liveMask,
					     uint16_t currentWorstPermille,
					     uint32_t now)
{
	uint8_t bestCh = 0;
	uint16_t bestWorst = 0;
	uint16_t bestCohortMean = 0;
	uint32_t bestWorstAge = 0xFFFFFFFFu;
	for (uint8_t ch = RF_RECOVERY_CHANNEL_MIN;
	     ch <= RF_RECOVERY_CHANNEL_MAX; ch += 2u) {
		if (ch == g_sessCh || rfRecoveryTargetFailed(ch))
			continue;
		const int idx = rfRecoveryChannelIndex(ch);
		if (idx < 0)
			continue;
		bool eligible = true;
		uint16_t worst = 1000u;
		uint32_t sum = 0;
		uint32_t oldestAge = 0;
		uint8_t count = 0;
		for (uint8_t s = 0; s < NSLOT; s++) {
			const uint8_t bit = (uint8_t)(1u << s);
			if (!(liveMask & bit))
				continue;
			if (g_channelEvidenceGoodCount[s][idx] <
				    RF_CHANNEL_EVIDENCE_WINDOWS ||
			    g_channelEvidenceMean[s][idx] <
				    RF_CHANNEL_EVIDENCE_MIN_SUCCESS_PERMILLE) {
				eligible = false;
				break;
			}
			const uint32_t age =
				(uint32_t)(now -
					   g_channelEvidenceLastGoodMs[s][idx]);
			if (age > RF_CHANNEL_EVIDENCE_MAX_AGE_MS) {
				eligible = false;
				break;
			}
			const uint16_t mean = g_channelEvidenceMean[s][idx];
			if (mean < worst)
				worst = mean;
			if (age > oldestAge)
				oldestAge = age;
			sum += mean;
			count++;
		}
		if (!eligible || !count)
			continue;
		if (worst <
		    (uint16_t)(currentWorstPermille +
			       RF_CHANNEL_RECOVERY_MIN_IMPROVEMENT_PERMILLE))
			continue;
		const uint16_t cohortMean = (uint16_t)(sum / count);
		if (bestCh == 0u || worst > bestWorst ||
		    (worst == bestWorst && cohortMean > bestCohortMean) ||
		    (worst == bestWorst && cohortMean == bestCohortMean &&
		     oldestAge < bestWorstAge)) {
			bestCh = ch;
			bestWorst = worst;
			bestCohortMean = cohortMean;
			bestWorstAge = oldestAge;
		}
	}
	if (bestCh)
		return bestCh;

	// Current packet evidence is authoritative. When no alternate channel has
	// fresh proof yet, consult learned history; if history also has no proven
	// option, explore exactly one never-tried pool member. Cached idle RSSI may
	// rank only that unexplored set and never overrides an explored channel.
	rfChannelHistoryEnsureLoaded();
	bestCh = rfChannelHistorySelectGoodPrior(g_sessCh);
	if (bestCh)
		return bestCh;
	bestCh = rfChannelHistorySelectUnexplored(g_sessCh);
	if (bestCh)
		return bestCh;
	return rfChannelHistorySelectBestRemaining(g_sessCh,
						   currentWorstPermille);
}

static void rfCohortQualityWindow(uint8_t liveMask, uint32_t now)
{
	rfChannelEvidenceSyncResidence();
	const bool recoveryCooldown = rfChannelRecoveryCooldownActive(now);
	bool allValid = true;
	bool wouldPending = false;
	uint16_t currentWorst = 1000u;

	for (uint8_t s = 0; s < NSLOT; s++) {
		const uint8_t bit = (uint8_t)(1u << s);
		if (!(liveMask & bit))
			continue;
		const uint32_t polls = g_linkQualityPolls[s];
		const uint32_t replies = g_linkQualityReplies[s];
		const uint16_t successPermille =
			polls ? (uint16_t)((replies * 1000u) / polls) : 0u;
		const bool valid = polls >= RF_LINK_QUALITY_MIN_POLLS;
		const bool bad = valid &&
				 successPermille <
					 RF_LINK_QUALITY_BAD_SUCCESS_PERMILLE;
		if (!rfJournalBuilderActive()) {
			if (recoveryCooldown) {
				g_linkQualityBadStreak[s] = 0;
			} else if (bad) {
				if (g_linkQualityBadStreak[s] != 0xFF)
					g_linkQualityBadStreak[s]++;
			} else {
				g_linkQualityBadStreak[s] = 0;
			}
			rfChannelEvidenceObserve(s, g_sessCh, successPermille,
						 valid, now);
			rfStartupChannelObserveWindow(s, successPermille,
						      valid);
		}
		if (!valid)
			allValid = false;
		else if (successPermille < currentWorst)
			currentWorst = successPermille;
		const bool residency = (uint32_t)(now - g_qosLastHopMs) >=
				       RF_LINK_QUALITY_MIN_RESIDENCY_MS;
		if (!recoveryCooldown && valid && residency &&
		    g_linkQualityBadStreak[s] >=
			    RF_LINK_QUALITY_BAD_STREAK_WINDOWS)
			wouldPending = true;
	}

	uint32_t historySum = 0;
	uint8_t historyCount = 0;
	for (uint8_t s = 0; s < NSLOT; s++) {
		const uint8_t bit = (uint8_t)(1u << s);
		if (!(liveMask & bit))
			continue;
		const uint32_t polls = g_linkQualityPolls[s];
		const uint32_t replies = g_linkQualityReplies[s];
		if (polls >= RF_LINK_QUALITY_MIN_POLLS) {
			historySum += (uint16_t)((replies * 1000u) / polls);
			historyCount++;
		}
	}
	const uint16_t historyMean =
		historyCount ? (uint16_t)(historySum / historyCount) : 0u;
	if (rfJournalBuilderActive()) {
		rfJournalBuilderObserveWindow(g_sessCh, currentWorst,
					      historyMean,
					      allValid && historyCount != 0u);
	} else {
		rfChannelHistoryObserve(g_sessCh, currentWorst, historyMean,
					allValid && historyCount != 0u);
	}
	for (int s = 0; s < NSLOT; s++)
		rfLinkQualityResetWindow(s);
	if (rfJournalBuilderActive())
		return;
	if (!allValid || !wouldPending)
		return;
	if (g_channelRecoveryDecidedThisResidence)
		return;

	g_channelRecoveryDecidedThisResidence = true;
	const uint8_t target =
		rfCohortSelectRecoveryChannel(liveMask, currentWorst, now);
	if (strictSwitchPolling()) {
		transport::channels().offer(g_sessCh, target, now);
		return;
	}
	rfChannelRecoverySetTarget(target);
	rfChannelRecoveryRequest(wouldPending);
}

static void rfLinkQualityTask()
{
	const unsigned long now = millis();
	rfChannelHistoryEnsureLoaded();

	if (g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive) {
		// Handoff acquisition and rollback are transition traffic, not a stable
		// channel residence. Discard those windows instead of learning from them.
		for (int s = 0; s < NSLOT; s++)
			rfLinkQualityResetWindow(s);
		g_linkQualityCheckMs = now;
		g_qosCheckMs = now;
		return;
	}
	if (g_ambientSurveyManual) {
		for (int s = 0; s < NSLOT; s++)
			rfLinkQualityResetWindow(s);
		g_linkQualityCheckMs = now;
		g_qosCheckMs = now;
		return;
	}
	if (!g_qos && !rfJournalBuilderActive())
		return;
	if (rfJournalBuilderActive() &&
	    g_rfJournalBuilderPhase != RF_JOURNAL_BUILDER_MEASURING) {
		for (int s = 0; s < NSLOT; s++)
			rfLinkQualityResetWindow(s);
		g_linkQualityCheckMs = now;
		g_qosCheckMs = now;
		return;
	}
	if ((uint32_t)(now - g_qosCheckMs) < RF_LINK_QUALITY_WINDOW_MS)
		return;
	g_linkQualityCheckMs = now;
	g_qosCheckMs = now;

	const uint8_t liveMask = rfChannelLiveMask(now);
	rfChannelEvidenceSyncParticipants(liveMask);
	if (!liveMask) {
		for (int s = 0; s < NSLOT; s++)
			rfLinkQualityResetWindow(s);
		return;
	}
	rfCohortQualityWindow(liveMask, now);
}
