#pragma once

static uint8_t rfChannelLiveMask(unsigned long now)
{
	uint8_t mask = 0;
	for (uint8_t s = 0; s < NSLOT; s++) {
		if (!g_slot[s].used || !g_connReplyMs[s])
			continue;
		if ((uint32_t)(now - g_connReplyMs[s]) < 1200u)
			mask |= (uint8_t)(1u << s);
	}
	return mask;
}

static int rfChannelMaskSlot(uint8_t mask)
{
	for (int s = 0; s < NSLOT; s++)
		if (mask & (uint8_t)(1u << s))
			return s;
	return -1;
}

static void rfLinkQualityResetWindow(int slot)
{
	if (slot < 0 || slot >= NSLOT)
		return;
	g_linkQualityPolls[slot] = 0;
	g_linkQualityReplies[slot] = 0;
}

static void rfLinkQualityNotePoll(int slot, bool reply)
{
	if (slot < 0 || slot >= NSLOT)
		return;
	g_linkQualityPolls[slot]++;
	if (reply)
		g_linkQualityReplies[slot]++;
}

static bool rfChannelRecoverySetTarget(uint8_t ch)
{
	if (ch != 0u && (ch < 4u || ch > 80u || (ch & 1u)))
		return false;
	if (g_recoveryTargetChannel != ch) {
		g_recoveryTargetChannel = ch;
		g_recoveryResidenceChannel = g_sessCh;
		g_recoveryRequestedThisResidence = false;
	}
	return true;
}

static void rfChannelRecoverySyncResidence()
{
	if (g_recoveryResidenceChannel == g_sessCh)
		return;
	g_recoveryResidenceChannel = g_sessCh;
	g_recoveryRequestedThisResidence = false;
	g_recoveryCooldownUntilMs = 0;
	g_recoveryFailedTargetMask = 0;
	g_recoveryLastFailedTarget = 0;
}

static int rfRecoveryChannelIndex(uint8_t ch)
{
	if (ch < RF_RECOVERY_CHANNEL_MIN || ch > RF_RECOVERY_CHANNEL_MAX ||
	    (ch & 1u))
		return -1;
	return (int)((ch - RF_RECOVERY_CHANNEL_MIN) >> 1);
}

static uint64_t rfRecoveryTargetBit(uint8_t ch)
{
	const int index = rfRecoveryChannelIndex(ch);
	return index >= 0 ? ((uint64_t)1u << index) : 0;
}

static bool rfRecoveryTargetFailed(uint8_t ch)
{
	if (strictSwitchPolling() && (ch == 2 || ch == 80))
		return true;
	const uint64_t bit = rfRecoveryTargetBit(ch);
	return bit && (g_recoveryFailedTargetMask & bit);
}

static bool rfChannelRecoveryCooldownActive(unsigned long now)
{
	return g_recoveryCooldownUntilMs &&
	       (int32_t)(g_recoveryCooldownUntilMs - now) > 0;
}

static void rfChannelRecoveryAbandonAutomaticAttempt(uint8_t target,
						     unsigned long now)
{
	const uint64_t bit = rfRecoveryTargetBit(target);
	if (bit)
		g_recoveryFailedTargetMask |= bit;
	g_recoveryLastFailedTarget = target;
	g_recoveryTargetChannel = 0;
	g_recoveryResidenceChannel = g_sessCh;
	g_recoveryRequestedThisResidence = false;
	g_channelRecoveryDecidedThisResidence = false;
	g_recoveryCooldownUntilMs = now + RF_CHANNEL_RECOVERY_RETRY_COOLDOWN_MS;
	for (int s = 0; s < NSLOT; s++) {
		rfLinkQualityResetWindow(s);
		g_linkQualityBadStreak[s] = 0;
	}
	g_linkQualityCheckMs = now;
	g_qosCheckMs = now;
}

static void rfStartupChannelBeginObservation(int slot)
{
	RfStartupChannelObservation &observation =
		g_startupChannelObservation[slot];
	memset(&observation, 0, sizeof observation);
	observation.active = true;
	observation.settledGood = true;
	observation.channel = g_sessCh;
	observation.priorGoodChannel = g_startupLastGoodChannel[slot];
}

static void rfStartupChannelTask()
{
	const unsigned long now = millis();
	for (int slot = 0; slot < NSLOT; slot++) {
		const bool up = g_slot[slot].used &&
				g_connReplyMs[slot] != 0u &&
				(uint32_t)(now - g_connReplyMs[slot]) < 300u;
		if (up && !g_startupWasUp[slot])
			rfStartupChannelBeginObservation(slot);
		if (!up && g_startupWasUp[slot])
			g_startupChannelObservation[slot].active = false;
		g_startupWasUp[slot] = up;
	}
}

static void rfStartupChannelObserveWindow(int slot, uint16_t successPermille,
					  bool valid)
{
	if (!valid || slot < 0 || slot >= NSLOT)
		return;
	RfStartupChannelObservation &observation =
		g_startupChannelObservation[slot];
	if (!observation.active || observation.channel != g_sessCh ||
	    observation.validWindows >= RF_STARTUP_CHANNEL_READY_WINDOWS)
		return;

	observation.validWindows++;
	if (observation.validWindows > RF_STARTUP_CHANNEL_SETTLE_WINDOWS &&
	    successPermille < RF_STARTUP_CHANNEL_GOOD_SUCCESS_PERMILLE)
		observation.settledGood = false;

	if (observation.validWindows != RF_STARTUP_CHANNEL_READY_WINDOWS)
		return;

	if (observation.settledGood)
		g_startupLastGoodChannel[slot] = observation.channel;
	rfStartupChannelMaybePersist(observation);
}

static void
rfStartupChannelMaybePersist(const RfStartupChannelObservation &observation)
{
	if (!observation.settledGood ||
	    observation.priorGoodChannel != observation.channel ||
	    g_rfStartupLastGoodChannel == observation.channel ||
	    g_startupPersistWrites >=
		    RF_STARTUP_CHANNEL_AUTO_PERSIST_MAX_WRITES_PER_BOOT)
		return;

	if (saveRfStartupLastGoodChannel(observation.channel))
		g_startupPersistWrites++;
}

static void rfChannelRecoveryRequest(bool wouldPending)
{
	if (g_channelLock)
		return;
	rfChannelRecoverySyncResidence();
	if (rfChannelRecoveryCooldownActive(millis()))
		return;
	if (!wouldPending || g_recoveryRequestedThisResidence)
		return;
	if (g_recoveryTargetChannel == 0u ||
	    g_recoveryTargetChannel == g_sessCh)
		return;
	if (g_rfChHandoffState != RF_CH_IDLE)
		return;

	// Allow one autonomous request per independently demonstrated degradation
	// episode. A failed stay-old result clears this latch only behind the retry
	// cooldown and resets the bad-window streak, so retries require fresh proof.
	g_recoveryRequestedThisResidence = true;
	// Automatic admission uses the continuously maintained neutral duration.
	// A fresh post-request report from every frozen participant is still required.
	rfHopTo(g_recoveryTargetChannel);
}

static int rfChannelHistoryPoolIndex(uint8_t ch)
{
	for (uint8_t i = 0; i < RF_CHANNEL_HISTORY_POOL_COUNT; i++)
		if (g_recoveryChannelPool[i] == ch)
			return (int)i;
	return -1;
}
