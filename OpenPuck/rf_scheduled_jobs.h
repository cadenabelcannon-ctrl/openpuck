#pragma once

static bool armSurvey(uint8_t ch)
{
	exchange.begin(g_curSlot, ch, 0, 0, 0);
	exchange.stage = ExchangeStage::Survey;
	radioBeat(4, g_curSlot, ch, false);
	uint8_t empty = 0;
	if (pollAsyncArm(exchange, &empty, 1))
		return true;
	exchange.stage = ExchangeStage::Idle;
	radioBeat(0, g_curSlot, ch, false);
	return false;
}
static void finishAuxiliary(const ExchangeResult &r)
{
	const auto stage = exchange.stage;
	exchange.stage = ExchangeStage::Idle;
	if (stage == ExchangeStage::Move) {
		bool ack = !r.fault && r.reply == POLL_RECEIVED &&
			   (rfrx[1] & 7) == (exchange.tag() & 7) &&
			   (!rfrx[0] || (rfrx[0] <= replyFrame::maximum &&
					 (rfrx[2] == 0xf1 || rfrx[2] == 0xf3)));
		if (ack && rfrx[0]) {
			auto k = exchange.slot;
			auto seq = g_rfHopInputReportSeq[k];
			rfDecodeReply(k, exchange.channel, 0xe4, true, true);
			if (seq != g_rfHopInputReportSeq[k])
				switchProCapture(k, r.receivedUs);
		}
		scoredProgress(millis(), ack);
	} else if (stage == ExchangeStage::Survey) {
		finishSurvey(exchange.channel,
			     !r.fault && NRF_RADIO->EVENTS_RSSIEND ?
				     (NRF_RADIO->RSSISAMPLE & 127u) :
				     0,
			     millis());
		++transport::stats().scans;
	} else if (stage == ExchangeStage::Handoff) {
		bool ok = r.reply == POLL_RECEIVED &&
			  (rfrx[1] & 7) == (exchange.tag() & 7) &&
			  (!rfrx[0] ||
			   (rfrx[0] <= replyFrame::maximum && rfrx[2] == 0xf1));
		finishTransferPhase(ok);
	} else if (!r.fault)
		++transport::stats().beacons;
}
static void scheduleAuxiliary()
{
	if (!g_rfHost || g_curSlot < 0 || g_curSlot >= NSLOT ||
	    millis() - g_connCooldown <= 2500u || g_ambientSurveyManual ||
	    rfJournalBuilderActive() || rfChannelHandoffOwnsRadio())
		return;
	const uint32_t now = millis();
	auto &m = adaptive::engine().move;
	const bool connected = anySlotLinkUp();
	const int peer = m.sending() ? m.slot : g_curSlot;
	const bool eligible = peer >= 0 && peer < NSLOT && g_slot[peer].used &&
			      !g_slotPoweredOff[peer] && g_connReplyMs[peer];
	const uint32_t age = eligible ? now - g_connReplyMs[peer] : 0;
	const bool priority = transport::Scheduler::rendezvous(
		age, now - g_lastDisc, connected, eligible, m.sending(),
		pollEngineRoom(1250u));
	if (m.sending() && !priority) {
		if (!pollEngineRoom(1700u))
			return;
		uint8_t data[] = { 0xe4, m.target(), 2, 80 };
		exchange.begin(m.slot, m.tune(now), g_pollPid[m.slot]++, 0, 0);
		exchange.stage = ExchangeStage::Move;
		radioBeat(5, m.slot, exchange.channel, false);
		if (pollAsyncArm(exchange, data, sizeof data)) {
			++m.step;
			++transport::stats().slot[m.slot].moves.commands;
		} else {
			link3Fault(m.slot);
			radioBeat(0, m.slot, exchange.channel, false);
			exchange.stage = ExchangeStage::Idle;
		}
		return;
	}
	bool focus = !g_slotPoweredOff[g_curSlot] && g_connReplyMs[g_curSlot] &&
		     PollCycle::focus(now - g_connReplyMs[g_curSlot]);
	bool small = pollEngineRoom(600u), large = pollEngineRoom(1250u);
	if (!small || (priority && !large)) {
		++transport::stats().deferrals;
		return;
	}
	auto job = priority ?
			   transport::Job::Discovery :
			   transport::scheduler().choose(
				   g_curSlot, connected, focus,
				   g_e1keepalive ? now - g_lastSessBeacon : 0,
				   now - g_lastDisc,
				   (policy.flags & spectrum::Background) &&
					   !g_rfChGroupActive,
				   small, large);
	if (job == transport::Job::Scan) {
		policyBackground();
		return;
	}
	if (job == transport::Job::None)
		return;
	bool disc = job == transport::Job::Discovery;
	uint8_t saved = 0;
	for (unsigned i = 0; i < NSLOT; i++)
		if (g_slot[i].used)
			saved |= 1u << i;
	const int s = priority ?
			      peer :
			      transport::scheduler().advertise(
				      disc, saved, g_curSlot, focus && !disc);
	if (s < 0 || !buildHostFrame(s))
		return;
	exchange.begin(s, disc ? 2 : g_sessCh, rftx[1], 0, 0);
	exchange.stage = disc ? ExchangeStage::Discovery :
				ExchangeStage::Beacon;
	radioBeat(3, s, exchange.channel, false);
	if (pollAsyncArm(exchange, rftx + 2, 18)) {
		if (priority)
			transport::stats().slot[s].discovery(age, m.sending());
		if (disc)
			g_lastDisc = now;
		else
			g_lastSessBeacon = now;
	} else {
		link3Fault(s);
		radioBeat(0, s, exchange.channel, false);
		exchange.stage = ExchangeStage::Idle;
	}
}
