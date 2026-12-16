#pragma once
// Reserve the existing group handoff state while the async scheduler
// interleaves E4 attempts with normal input polls and pending rumble.
static void scoredProgress(uint32_t now, bool ack = false)
{
	auto &e = adaptive::engine();
	auto &m = e.move;
	if (m.phase == adaptive::Move::Idle || radioInFlight())
		return;
	auto &log = transport::stats().slot[m.slot].moves;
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
	uint8_t t = e.pick(g_sessCh);
	if (!t || !rfChannelGroupBegin(g_sessCh, t, mask, now, false))
		return false;
	auto &log = transport::stats().slot[s].moves;
	if (e.alternate & mask)
		++log.backup;
	else
		++log.burst;
	linkStatsHandoff(mask);
	e.move.start(s, g_sessCh, t, now);
	if (policy.attempts < 255)
		++policy.attempts;
	policy.lastFrom = g_sessCh;
	policy.lastTo = t;
	policy.oldDb = e.band(g_sessCh).avg >> 16;
	policy.newDb = e.band(t).avg >> 16;
	return true;
}
