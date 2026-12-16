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
	if (stage == ExchangeStage::Survey) {
		int i = spectrum::index(exchange.channel);
		if (i >= 0)
			finishSurvey(i,
				     !r.fault && NRF_RADIO->EVENTS_RSSIEND ?
					     (NRF_RADIO->RSSISAMPLE & 127u) :
					     0,
				     millis());
		++transport::stats().scans;
	} else if (stage == ExchangeStage::Handoff) {
		bool ok = r.reply == POLL_RECEIVED &&
			  (rfrx[1] & 7) == (exchange.tag() & 7) &&
			  (!rfrx[0] || (rfrx[0] <= 96 && rfrx[2] == 0xf1));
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
	bool connected = anySlotLinkUp();
	bool focus = !g_slotPoweredOff[g_curSlot] && g_connReplyMs[g_curSlot] &&
		     PollCycle::focus(now - g_connReplyMs[g_curSlot]);
	bool small = pollEngineRoom(600u), large = pollEngineRoom(1250u);
	if (!small) {
		++transport::stats().deferrals;
		return;
	}
	auto job = transport::scheduler().choose(
		g_curSlot, connected, focus,
		g_e1keepalive ? now - g_lastSessBeacon : 0, now - g_lastDisc,
		(policy.flags & spectrum::Background) && !g_rfChGroupActive,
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
	const int s = transport::scheduler().advertise(disc, saved, g_curSlot,
						       focus && !disc);
	if (s < 0 || !buildHostFrame(s))
		return;
	exchange.begin(s, disc ? 2 : g_sessCh, rftx[1], 0, 0);
	exchange.stage = disc ? ExchangeStage::Discovery :
				ExchangeStage::Beacon;
	radioBeat(3, s, exchange.channel, false);
	if (pollAsyncArm(exchange, rftx + 2, 18)) {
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
