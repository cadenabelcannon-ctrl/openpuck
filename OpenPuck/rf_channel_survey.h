#include "adaptive_map.h"
#pragma once

static uint32_t policyLastScan;
static uint8_t policyCursor, policyScanFaults;
static bool policyStarted;

void link5SettingsChanged()
{
	const uint8_t v = cfgExtRead(CFG_EXT_LINK5);
	// The erased extension is 0xff. Retain the owner's channel move setting.
	policy.flags =
		(v < 32 ? v : 31u) |
		(cfgExtRead(CFG_EXT_HITCH_MOVES) != 0 ? spectrum::Moves : 0);
	if (!(policy.flags & spectrum::Moves) ||
	    !(policy.flags & spectrum::Rollback))
		policy.trial = policy.returnDue = false;
}

static void policyMasks(uint16_t &avoid, uint16_t &good)
{
	for (unsigned i = 0; i < spectrum::bands; i++) {
		const auto grade = rfChannelHistoryDesignation(i);
		if ((strictSwitchPolling() && spectrum::pool[i] == 80) ||
		    grade == RF_CHANNEL_POOR ||
		    rfRecoveryTargetFailed(spectrum::pool[i]))
			avoid |= 1u << i;
		const auto &prior = radioMemory.band[i];
		if (grade == RF_CHANNEL_GOOD ||
		    (radioMemory.version && (policy.flags & spectrum::Memory) &&
		     !(avoid & (1u << i)) &&
		     policy.air[i].floorDb(millis()) >= 85 &&
		     ((prior.weight >= 4 && prior.delivery >= 95) ||
		      (prior.trials && prior.worst >= 80 &&
		       prior.confidence > prior.penalty))))
			good |= 1u << i;
	}
}

// Never share DMA memory with a pending exchange. The only legal entry
// points are before acquisition and after a completed cycle in loop().
static uint8_t policyEnergy(uint8_t ch)
{
	if (radioInFlight() || NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled ||
	    !pollSurveyClock())
		return 0;
	const uint32_t freq = NRF_RADIO->FREQUENCY;
	const uint32_t start = pollAsyncClock(), wall = millis();
	auto within = [&](uint32_t limit) {
		return pollAsyncClock() - start < limit && millis() - wall < 2u;
	};
	rfConfigIdle(ch);
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->EVENTS_READY = 0;
	NRF_RADIO->TASKS_RXEN = 1;
	while (!NRF_RADIO->EVENTS_READY && within(120u)) {
	}
	uint8_t peak = 0;
	for (unsigned n = 0; n < 10 && NRF_RADIO->EVENTS_READY && within(170u);
	     n++) {
		NRF_RADIO->EVENTS_RSSIEND = 0;
		NRF_RADIO->TASKS_RSSISTART = 1;
		while (!NRF_RADIO->EVENTS_RSSIEND && within(185u)) {
		}
		if (!NRF_RADIO->EVENTS_RSSIEND)
			break;
		const uint8_t x = NRF_RADIO->RSSISAMPLE & 127u;
		if (x && (!peak || x < peak))
			peak = x;
	}
	NRF_RADIO->SHORTS = 0;
	NRF_RADIO->TASKS_RSSISTOP = 1;
	NRF_RADIO->TASKS_DISABLE = 1;
	const uint32_t stop = pollAsyncClock(), stopWall = millis();
	while (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled &&
	       pollAsyncClock() - stop < 200u && millis() - stopWall < 2u) {
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->EVENTS_READY = 0;
	NRF_RADIO->EVENTS_RSSIEND = 0;
	NRF_RADIO->FREQUENCY = freq;
	return NRF_RADIO->STATE == RADIO_STATE_STATE_Disabled ? peak : 0;
}

static uint32_t sweepStart, sweepLast;
static uint8_t sweepIndex;
static bool sweeping, sweepOk;
static void policyStartup()
{
	policyStarted = true;
#if defined(OPK_TEST_ONLY) && OPK_TEST_ONLY
	transport::scheduler().rescue = false;
#else
	transport::scheduler().rescue = cfgExtRead(CFG_EXT_RESCUE) != 0;
#endif
	radioStartSafety();
	link5SettingsChanged();
	if (g_channelLock) {
		sweeping = false;
		policy.startCh = g_sessCh;
		policy.resetWindow(g_sessCh, millis());
		return;
	}
	if (!strictSwitchPolling() || !g_rfHost || !g_connOn ||
	    g_rfChGroupActive || rfJournalBuilderActive())
		return;
	const uint32_t start = millis();
	rfChannelHistoryEnsureLoaded();
	const uint8_t saved = g_lastSession[LS_V6_LEN + 3];
	if (g_lastSession[0] >= 7 && spectrum::index(saved) >= 0)
		policy.remembered = saved;
	if (radioMemory.version && radioMemory.preferred)
		policy.remembered = radioMemory.preferred;
	sweepStart = start;
	sweepLast = start - 13u;
	sweeping = true;
	sweepOk = true;
	sweepIndex = policyScanFaults = 0;
}
static void startupStep(bool idle)
{
	if (!sweeping)
		return;
	uint32_t now = millis();
	if (!idle || !strictSwitchPolling() || g_rfChGroupActive ||
	    rfJournalBuilderActive()) {
		sweeping = false;
		return;
	}
	if ((policy.flags & spectrum::Startup) &&
	    sweepIndex < 3 * adaptive::bands && now - sweepStart < 1900u &&
	    policyScanFaults < 3) {
		if (now - sweepLast < 13u)
			return;
		sweepLast = now;
		uint8_t ch = 4 + 2 * (sweepIndex % adaptive::bands);
		int i = spectrum::index(ch);
		uint8_t db = policyEnergy(ch);
		if (db) {
			policyScanFaults = 0;
			adaptive::engine().sample(ch, db);
			if (i >= 0)
				policy.air[i].add(db, now);
			++policy.scans;
		} else {
			++policyScanFaults;
			++policy.skips;
			sweepOk = false;
		}
		if ((++sweepIndex % adaptive::bands) == 0) {
			if (sweepOk)
				++policy.bootSweeps;
			sweepOk = true;
		}
		return;
	}
	sweeping = false;
	uint16_t avoid = 0, good = 0;
	policyMasks(avoid, good);
	uint8_t pick = g_sessCh;
	if ((policy.flags & spectrum::Memory) && policy.remembered &&
	    !(avoid & (1u << spectrum::index(policy.remembered))) &&
	    (!radioMemory.provisional ||
	     policy.air[spectrum::index(policy.remembered)].floorDb(millis()) >=
		     85))
		pick = policy.remembered;
	if ((policy.flags & spectrum::Moves) && g_qos &&
	    policy.bootSweeps >= 1) {
		const uint8_t better = adaptive::engine().pick(0, now);
		if (better)
			pick = better;
	}
	if (pick != g_sessCh)
		rfChannelRetuneNoControllers(pick, millis());
	policy.startCh = g_sessCh;
	policy.resetWindow(g_sessCh, millis());
}

static void finishSurvey(unsigned ch, uint8_t db, uint32_t now)
{
	int i = spectrum::index(ch);
	if (!db || db > 127u) {
		policyScanFaults++;
		policy.skips++;
		return;
	}
	policyScanFaults = 0;
	adaptive::engine().sample(ch, db);
	if (i >= 0)
		policy.air[i].add(db, now);
	policy.scans++;
}

static void policyBackground()
{
	if (!(policy.flags & spectrum::Background) || !strictSwitchPolling() ||
	    !pollAsyncSelected() || !policy.hasInput ||
	    policy.current != g_sessCh || policy.owner >= NSLOT ||
	    g_slotPoweredOff[policy.owner] || policyScanFaults >= 3 ||
	    g_rfChGroupActive || g_rfChHandoffState != RF_CH_IDLE ||
	    rfJournalBuilderActive() || g_ambientSurveyRunning ||
	    g_ambientSurveyManual)
		return;
	const uint32_t now = millis();
	if (now - policyLastScan < 4u || now - policy.lastFresh > 1u ||
	    !pollEngineRoom(2500u))
		return;
	policyLastScan = now;
	// Visit each recovery channel once per sweep.
	const uint8_t i = policyCursor;
	policyCursor = (i + 1) % adaptive::bands;
	uint8_t ch = 4 + 2 * i;
	if (!armSurvey(ch))
		finishSurvey(ch, 0, now);
}

static uint8_t policyTarget(uint32_t now)
{
	if (rfChannelRecoveryCooldownActive(now))
		return 0;
	const int s = policyOwner(now);
	if (s < 0 || s != policy.owner)
		return 0;
	bool neutral = true;
	for (int k = 0; k < NSLOT; k++) {
		if (k != s && (!g_connReplyMs[k] || g_slotPoweredOff[k] ||
			       now - g_connReplyMs[k] >= 1200u))
			continue;
		if (!g_rfHopInputNeutralSinceMs[k] ||
		    now - g_rfHopInputNeutralSinceMs[k] < 500u ||
		    now - g_rfHopInputLastReportMs[k] >
			    RF_CHANNEL_HANDOFF_INPUT_REPORT_FRESH_MS)
			neutral = false;
	}
	if (!neutral && !policy.trial)
		return 0;
	uint16_t avoid = 0, good = 0;
	policyMasks(avoid, good);
	// A return to the last working channel is based on delivery evidence.
	return transport::channels().choose(policy, now, avoid, good, neutral);
}

void resetRetryCounts()
{
	policy.retry.resetCounts();
}

void link5Report(uint8_t *out)
{
	memset(out, 0, spectrum::reportSize);
	const uint32_t now = millis();
	auto put = [&](unsigned off, uint32_t x) {
		for (unsigned i = 0; i < 4; i++)
			out[off + i] = x >> (8 * i);
	};
	out[0] = 1;
	out[1] = policy.flags;
	out[2] = policy.startCh;
	out[3] = g_channelLock ? 0 : policy.preference(now);
	out[4] = policy.bootSweeps;
	out[5] = policy.attempts;
	out[6] = policy.moved;
	out[7] = policy.returns;
	out[8] = policy.failures;
	out[9] = policy.lastFrom;
	out[10] = policy.lastTo;
	out[11] = policy.oldDb;
	out[12] = policy.newDb;
	out[13] = policy.wanted	   ? 1 :
		  policy.returnDue ? 3 :
		  policy.trial	   ? 2 :
				     0;
	out[14] = policy.remembered;
	out[15] = policy.current;
	put(16, policy.scans);
	put(20, policy.skips);
	for (unsigned i = 0; i < 4; i++) {
		put(24 + 8 * i, policy.retry.total[i]);
		put(28 + 8 * i, policy.retry.wins[i]);
	}
	for (unsigned i = 0; i < spectrum::bands; i++) {
		out[56 + 3 * i] = spectrum::pool[i];
		out[57 + 3 * i] = policy.air[i].floorDb(now);
		out[58 + 3 * i] = policy.air[i].count;
	}
	// Replace the unused report tail only. Old frames have
	// best-arm 0..3 at byte 106. The two counts saturate at 24 bits.
	const auto &r = policy.retry;
	for (unsigned i = 0; i < 3; i++) {
		out[98 + i] = r.gated >> (8 * i);
		out[101 + i] = r.early >> (8 * i);
	}
	out[104] = r.large;
	out[105] = r.large >> 8;
	out[106] = 0xc0 | r.lateMask;
	out[107] = r.maximum;
}
