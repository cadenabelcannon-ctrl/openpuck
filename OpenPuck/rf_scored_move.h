#pragma once
// Reserve the existing group handoff state while the async scheduler
// interleaves E4 attempts with normal input polls and pending rumble.
static void scoredProgress(uint32_t now, bool ack = false)
{
	auto &e = adaptive::engine();
	auto &m = e.move;
	if (m.phase == adaptive::Move::Idle || radioInFlight())
		return;
	auto &line = transport::stats().slot[m.slot];
	auto &log = line.moves;
	auto before = m.phase;
	auto action = m.advance(now, g_rfHopInputReportSeq[m.slot], ack);
	if (m.phase == adaptive::Move::Reverse && before != m.phase)
		++log.reversed;
	if (ack) {
		if (before == adaptive::Move::Send)
			++log.ack;
		else if (before == adaptive::Move::Reverse)
			++log.restored;
	}
	if (!g_rfChGroupActive || !strictSwitchPolling() ||
	    !pollAsyncSelected() || !g_connOn || g_slotPoweredOff[m.slot]) {
		++log.aborted;
		action = adaptive::Move::Restore;
	}
	if (action == adaptive::Move::Wait)
		return;
	bool ok = action == adaptive::Move::Commit;
	g_sessCh = action == adaptive::Move::Restore ? m.from : m.to;
	g_lastSessBeacon = 0;
	rfChannelHistorySyncResidence();
	rfLinkQualityResetWindow(m.slot);
	if (action == adaptive::Move::Retune)
		return;
	// Commit requires a matched E4 ACK, then a new sequence on the
	// destination. An ACK payload alone cannot satisfy that test.
	line.finishMapMove(m.to,
			   ok && m.from == g_rfChHandoffOld &&
				   m.to == g_rfChHandoffTarget,
			   now - g_rfChHandoffStartedMs);
	// End the exclusive transition even if the controller was switched off.
	// Continue checking both candidate primaries in ordinary poll slots.
	if (before == adaptive::Move::Reverse &&
	    action == adaptive::Move::Restore && g_connOn &&
	    !g_slotPoweredOff[m.slot] && !g_channelLock &&
	    strictSwitchPolling()) {
		e.hunt.begin(m.slot, m.from, m.to);
		++log.hunts;
	}
	e.search[m.slot].clear();
	rfChannelGroupAbort();
	g_lastChannelHopMs = g_qosLastHopMs = now;
	g_recoveryTargetChannel = 0;
	rfChannelRecoverySyncResidence();
	linkStatsLogMove(m.from, m.to, LS_CAUSE_HITCH, ok, now);
	g_statsCh = g_sessCh;
	if (ok) {
		++log.verified;
		if (policy.moved < 255)
			++policy.moved;
	} else if (policy.failures < 255)
		++policy.failures;
	policy.resetWindow(g_sessCh, now);
	e.finish(ok, now);
}
static bool scoredStart(uint32_t now)
{
	auto &e = adaptive::engine();
	if (e.move.phase != adaptive::Move::Idle) {
		scoredProgress(now);
		return true;
	}
	auto &h = e.hunt;
	if (h.active()) {
		if (radioInFlight())
			return true;
		const uint8_t others = rfChannelLiveMask(now) & ~(1u << h.slot);
		if (others || g_channelLock || g_rfChGroupActive ||
		    !strictSwitchPolling() || !g_connOn ||
		    g_slotPoweredOff[h.slot] || g_sessCh != h.oldCh ||
		    rfJournalBuilderActive() || g_ambientSurveyManual) {
			h.cancel();
		} else if (h.found) {
			auto &line = transport::stats().slot[h.slot];
			if (h.found == h.newCh) {
				++line.moves.foundNew;
				linkStatsLogMove(h.oldCh, h.newCh,
						 LS_CAUSE_OTHER, true, now);
				g_sessCh = g_statsCh = h.newCh;
				g_lastSessBeacon = 0;
				g_lastChannelHopMs = g_qosLastHopMs = now;
				rfChannelHistorySyncResidence();
				rfChannelRecoverySyncResidence();
				rfLinkQualityResetWindow(h.slot);
				e.blocked = 0;
			} else
				++line.moves.foundOld;
			line.connected(g_sessCh, true);
			e.search[h.slot].clear();
			e.last = now;
			policy.resetWindow(g_sessCh, now);
			h.cancel();
		}
		return false;
	}
	if (g_channelLock || !g_qos || !(policy.flags & spectrum::Moves) ||
	    !g_connOn || !strictSwitchPolling() || !pollAsyncSelected() ||
	    g_rfChGroupActive || g_rfChHandoffState != RF_CH_IDLE ||
	    g_channelPolicyPending || policy.trial ||
	    rfJournalBuilderActive() || g_ambientSurveyRunning ||
	    g_ambientSurveyManual || radioInFlight())
		return false;
	uint8_t mask = rfChannelLiveMask(now);
	if (!mask || (mask & (mask - 1)))
		return false;
	int s = rfChannelMaskSlot(mask);
	if (s < 0 || !e.due(s, g_sessCh, now))
		return false;
	e.pending &= ~mask;
	uint8_t t = e.pick(g_sessCh, now);
	if (!t || !rfChannelGroupBegin(g_sessCh, t, mask, now, false))
		return false;
	auto &line = transport::stats().slot[s];
	auto &log = line.moves;
	if (e.alternate & mask)
		++log.backup;
	else
		++log.burst;
	linkStatsHandoff(mask);
	e.move.start(s, g_sessCh, t, now);
	line.beginMapMove(g_sessCh, t);
	if (policy.attempts < 255)
		++policy.attempts;
	policy.lastFrom = g_sessCh;
	policy.lastTo = t;
	policy.oldDb = e.band(g_sessCh).avg >> 16;
	policy.newDb = e.band(t).avg >> 16;
	return true;
}
