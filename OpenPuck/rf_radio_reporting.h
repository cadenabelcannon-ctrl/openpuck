#pragma once

static bool g_channelPolicyFeeding;
static unsigned long g_channelPolicyLastTickMs = 0;
static uint8_t g_statsCh = 0; // last channel the move log saw (link_stats.h)

// Keep the policy owner stable while the first deadline rotates.
// Every participant must be neutral before an automatic handoff.
static int policyOwner(unsigned long now)
{
	for (int s = 0; s < NSLOT; s++)
		if (g_slot[s].used && !g_slotPoweredOff[s] &&
		    g_connReplyMs[s] && now - g_connReplyMs[s] < 2500u)
			return s;
	return -1;
}
static void observeCohort(int slot, bool fresh, bool loss, uint32_t now)
{
	int owner = policyOwner(now);
	if (owner != slot)
		return;
	g_channelPolicyFeeding = g_rfChHandoffState == RF_CH_IDLE &&
				 !g_rfChGroupActive;
	if (g_channelPolicyFeeding && strictSwitchPolling() &&
	    !rfJournalBuilderActive())
		policy.observe(slot, g_sessCh, now, fresh, loss);
}
static ChannelSamples samples[spectrum::bands];
static uint32_t lastInput[4], playCount[4];
static uint8_t lastBand[4];
static void observeRadio(uint8_t slot, uint8_t ch, bool fresh, bool retried,
			 uint32_t now)
{
	int i = spectrum::index(ch);
	if (i < 0)
		return;
	uint32_t gap = lastInput[slot] && lastBand[slot] == ch ?
			       now - lastInput[slot] :
			       0;
	if (fresh || (gap && gap < 1000))
		samples[i].add(fresh, g_linkRssi[slot], gap, retried);
	if (fresh) {
		lastInput[slot] = now;
		lastBand[slot] = ch;
		++playCount[slot];
	}
}
void radioExport(RadioMemory &out)
{
	rfChannelHistoryEnsureLoaded();
	out = radioMemory;
	out.version = 1;
	out.order = g_channelHistoryPersistentOrderCounter;
	out.flags = policy.flags;
	out.engine = pollMode(cfgExtRead(CFG_EXT_ENGINE));
	out.rescue = transport::scheduler().rescue;
	if (!radioMemory.version)
		out.slot = 255;
	uint32_t most = 0;
	for (int s = 0; s < NSLOT; s++)
		if (playCount[s] > most) {
			most = playCount[s];
			out.slot = s;
		}
	auto preferred = g_channelLock ? 0 : policy.preference(millis());
	if (preferred && spectrum::index(preferred) >= 0)
		out.preferred = preferred;
	for (unsigned i = 0; i < spectrum::bands; i++) {
		auto &b = out.band[i];
		if (!out.provisional || g_channelHistoryPersistentTrials[i]) {
			b.worst = g_channelHistoryPersistentWorstPct[i];
			b.mean = g_channelHistoryPersistentMeanPct[i];
			b.confidence = g_channelHistoryPersistentConfidence[i];
			b.trials = g_channelHistoryPersistentTrials[i];
			b.penalty = g_channelHistoryPersistentPenalty[i];
			b.order = g_channelHistoryPersistentRecentOrder[i];
		}
		auto noise = policy.air[i].floorDb(millis());
		if (noise)
			b.noise = noise;
		samples[i].publish(b);
	}
	out.seal();
}
