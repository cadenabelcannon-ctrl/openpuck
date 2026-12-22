#include "adaptive_map.h"
#pragma once

// Throttle: bonded slots that haven't replied in SLOT_COLD_MS are polled at most every SLOT_COLD_RETRY_MS
// instead of every cycle. This keeps the online controllers at full 250 Hz while barely touching offline ones.
#define SLOT_COLD_MS 5000u
#define SLOT_COLD_RETRY_MS 2000u
// Quiet tier: a slot that WAS replying but has been silent past SLOT_QUIET_MS (controller powering off, out
// of range) backs off to SLOT_QUIET_RETRY_MS retries instead of full-rate polling until SLOT_COLD_MS demotes
// it. Without this, a power-off left the slot at 250 Hz for 5 s with EVERY poll burning the whole g_rxWin
// (~2 ms) waiting for a reply that never comes -- with two controllers powered off together that is ~100%
// radio duty, the churn window the power-off watchdog hang (issue #72 repro) lives in. Recovery stays snappy:
// the first reply re-warms the slot to full rate, so a controller returning from a fade waits <= one retry.
// A weak link fades for seconds, and the controller drops the session if it
// hears no polls for a while, so a fading slot must keep full-rate polling
// through that window. Only an announced power-off backs off immediately.
#define SLOT_QUIET_MS 2500u
#define SLOT_QUIET_RETRY_MS 50u
static unsigned long g_slotLastAttemptMs[NSLOT] = {};

static PollSlots leaders;
static uint8_t primary;
static bool seeded;

static bool strictSwitchPolling()
{
	return !transport::scheduler().tripped && g_usbMode == MODE_SW_PRO &&
	       pollMode(cfgExtRead(CFG_EXT_ENGINE)) == POLL_ASYNC;
}

static bool afterAsync;

// Four new polls wrap the two-bit ID just as the search can reach a
// backup. Identical E3 bytes and ID can replay the last queued report.
struct PollIdGuard {
	uint8_t tag = 0, remaining = 0;

	void begin(PollCycle &c)
	{
		if (!remaining)
			return;
		--remaining;
		if (!remaining && c.firstBackup && c.tag() == tag) {
			// The pad might also have heard the next poll while
			// its answer was lost. Avoid both IDs on this wrap.
			c.pid += 2;
		}
	}

	void observe(const PollCycle &c, bool accepted, uint8_t echo,
		     uint8_t &next)
	{
		if (!accepted || c.opcode != 0xe3 || (echo & 7) != c.tag())
			return;
		tag = c.tag();
		remaining = c.combined ? 0 : 4;
		// Advance from the substituted ID only if it was echoed.
		if (c.firstBackup)
			next = c.pid + 1;
	}
};
static PollIdGuard pollIds[NSLOT];

bool radioInFlight()
{
	return exchange.stage != ExchangeStage::Idle;
}

static void finishCycle(uint8_t k, uint8_t ch, PollMode engine, uint32_t seq,
			uint32_t f1, bool recovery, bool contact = false)
{
	const uint32_t done = millis();
	const bool fresh = g_rfHopInputReportSeq[k] != seq;
	const bool replied = contact || g_stF1[k] != f1 || fresh;
	const bool lossGap =
		linkStatsPoll(k, replied, fresh, done, ch, engine, recovery);
	observeCohort(k, fresh, lossGap, done);
	g_stPoll[k]++;
	g_connPoll++;
}

static void startAsyncPoll();
static uint8_t peers, probe;
static PollSlots peerOrder, probeOrder;
static uint32_t probedAt;
static void closeAsync(bool fault = false)
{
	// A failed arm or lost launch is a fault, not evidence of
	// polling. A retry or relay fault still has a completed poll.
	if (!fault || (exchange.stage != ExchangeStage::Poll &&
		       exchange.stage != ExchangeStage::Peer))
		finishCycle(exchange.slot, exchange.channel, POLL_ASYNC,
			    exchange.seq, exchange.f1, exchange.recovery,
			    exchange.emptyContact);
	exchange.stage = ExchangeStage::Idle;
	if (!fault && !peers && probe &&
	    transport::scheduler().link[primary].state ==
		    transport::State::Healthy) {
		peers = probe;
		probe = 0;
	}
	if (!fault && peers && pollEngineRoom(1700u)) {
		int k = peerOrder.pick(peers, peers);
		peers &= ~(1u << k);
		g_curSlot = k;
		g_slotLastAttemptMs[k] = millis();
		exchange.begin(k, g_sessCh, g_pollPid[k]++,
			       g_rfHopInputReportSeq[k], g_stF1[k]);
		exchange.stage = ExchangeStage::Peer;
		startAsyncPoll();
		return;
	}
	g_curSlot = primary;
	radioBeat(0, primary, g_sessCh, false);
	peers = probe = 0;
	// Give beacons, flash and channel policy one maintenance pass
	// even when a late retry already consumed the whole period.
	afterAsync = true;
}

static uint8_t attemptChannel(const PollCycle &c)
{
	return c.stage == ExchangeStage::Retry ||
			       c.stage == ExchangeStage::Poll ||
			       c.stage == ExchangeStage::Peer ?
		       c.physical :
		       c.channel;
}
static void startAsyncPoll()
{
	// Only the radio transaction retunes. Keep the logical poll,
	// session address, packet ID and subsequent relay on the home link.
	auto &e = adaptive::engine();
	auto &c = exchange;
	auto &line = transport::stats().slot[c.slot];
	bool retry = c.stage == ExchangeStage::Retry;
	bool solo = !peers && !probe && c.stage != ExchangeStage::Peer &&
		    !g_channelLock && !g_rfChGroupActive &&
		    g_rfChHandoffState == RF_CH_IDLE;
	c.reconciling = solo && e.hunt.matches(c.slot, c.channel);
	c.physical = c.channel;
	c.sampleArm = 0;
	if (c.reconciling) {
		if (retry)
			c.physical = e.hunt.retry();
	} else {
		bool wasExpired = e.search[c.slot].expired;
		c.sampleArm = e.search[c.slot].choose(
			c.channel,
			retry ? pollAsyncClock() + PollPlan::guard +
					c.retryOffset :
				pollLaunchEstimate(),
			solo && line.ready && line.home == c.channel &&
				!e.hunt.active());
		if (!wasExpired && e.search[c.slot].expired &&
		    adaptive::primary(c.channel)) {
			e.resetHistory(c.slot);
			e.band(c.channel).penalize(millis());
			++line.moves.expired;
		}
		if (c.sampleArm == 2)
			c.physical = 2;
		if (c.sampleArm == 3)
			c.physical = 80;
	}
	if (!retry) {
		c.firstBackup = c.physical != c.channel;
		pollIds[c.slot].begin(c);
	}
	PollCycle tx = exchange;
	tx.channel = attemptChannel(tx);
	radioBeat(exchange.stage == ExchangeStage::Poll ? 1 : 6, exchange.slot,
		  tx.channel, false);
	// A retry must carry the same E3 bytes and packet ID. Only one
	// exchange owns the radio until this cycle finishes.
	static uint8_t frame[RELAY_FRAME_SIZE];
	static uint8_t length;
	if (!retry) {
		length = 0;
		if (solo && !e.hunt.active() && !c.sampleArm &&
		    transport::scheduler().link[c.slot].state ==
			    transport::State::Healthy &&
		    !e.search[c.slot].missing) {
			length = rfTakeRelay(frame, true, true);
		}
		c.combined = length != 0;
		if (!length) {
			length = 1;
			frame[0] = 0xe3;
		}
	}
	tx.measureAddress = !retry && (policy.flags & spectrum::Timing) &&
			    !c.firstBackup && !c.reconciling;
	tx.gateAddress = tx.measureAddress && policy.retry.narrow(c.slot);
	c.pollLength = length;
	if (!pollAsyncArm(tx, frame, length)) {
		link3Fault(exchange.slot);
		closeAsync(true);
	} else if (!retry && c.combined) {
		if (line.moves.combined < 65535)
			++line.moves.combined;
		++g_stRelay[c.slot];
	}
}

void rfAsyncService()
{
	ExchangeResult r;
	if (!pollAsyncRead(r))
		return;
	auto &c = exchange;
	const uint8_t k = c.slot;
	if (c.stage >= ExchangeStage::Beacon) {
		radioBeat(0, k, c.channel, false);
		if (r.fault)
			link3Fault(k);
		finishAuxiliary(r);
		return;
	}
	auto &timeline = transport::stats().slot[k];
	if (!r.fault && r.reply == POLL_RECEIVED && rfrx[0] > 96 &&
	    rfrx[0] <= replyFrame::maximum && rfrx[2] == 0xf1 &&
	    policy.retry.large < 65535)
		++policy.retry.large;
	if (c.stage == ExchangeStage::Map) {
		const bool match =
			!r.fault && r.reply == POLL_RECEIVED &&
			(rfrx[1] & 7) == (c.tag() & 7) &&
			(!rfrx[0] || (rfrx[0] <= replyFrame::maximum &&
				      (rfrx[2] == 0xf1 || rfrx[2] == 0xf3)));
		if (c.opcode == 0xe4)
			timeline.response(match);
		if (match) {
			adaptive::engine().search[k].clear();
			timeline.lastRxUs = r.receivedUs;
		}
		// An ACK payload can also carry input. Keep button edges without
		// counting a setup reply as a second E3 poll.
		if (match && rfrx[0]) {
			const uint32_t prior = g_rfHopInputReportSeq[k];
			rfDecodeReply(k, c.channel, 0xe4, true, true);
			if (g_rfHopInputReportSeq[k] != prior)
				switchProCapture(k, r.receivedUs);
		}
		if (r.fault)
			link3Fault(k);
		closeAsync(r.fault);
		return;
	}
	const bool relay = c.stage == ExchangeStage::Relay;
	if (r.fault) {
		link3Fault(k);
		closeAsync(true);
		return;
	}
	if (c.stage == ExchangeStage::Poll) {
		g_lastPollUs = r.launchUs;
		link3Launch(k, r.slipUs);
	}

	if (r.measured)
		policy.retry.sample(k, r.gated, r.early,
				    r.reply == POLL_RECEIVED, r.addressUs,
				    c.pollLength);
	const uint32_t previousReply = g_connReplyMs[k];
	const uint32_t seq = g_rfHopInputReportSeq[k];
	const uint32_t before = g_stF1[k];
	const uint8_t got = rfDecodeReply(k, attemptChannel(c), c.opcode,
					  r.reply != POLL_MISS,
					  r.reply == POLL_RECEIVED);
	const bool updated = g_rfHopInputReportSeq[k] != seq;
	const bool empty = c.emptyAck(r.reply == POLL_RECEIVED, rfrx[0],
				      rfrx[1],
				      previousReply && !g_slotPoweredOff[k]);
	if (empty) {
		c.emptyContact = true;
		const uint32_t now = millis();
		// Preserve reconnect setup if an empty ACK beats the first F1.
		if (now - previousReply >= 500u)
			timeline.connected(c.channel, true);
		g_connReplyMs[k] = now;
	}
	if (relay)
		timeline.relay(r.launchUs);
	else
		timeline.pollContact(r.launchUs, empty,
				     c.physical != c.channel);
	const bool accepted = empty || (r.reply == POLL_RECEIVED && rfrx[0] &&
					rfrx[0] <= replyFrame::maximum &&
					(rfrx[2] == 0xf1 || rfrx[2] == 0xf3));
	if (!relay)
		pollIds[k].observe(c, accepted, rfrx[1], g_pollPid[k]);
	const bool alternate = !relay && c.physical != c.channel;
	auto &engine = adaptive::engine();
	// Private E3 only. An address match is a hint for the search clock,
	// never a valid ACK, input, migration confirmation or link refresh.
	const bool badHome = r.reply == POLL_BAD_CRC && c.opcode == 0xe3 &&
			     !relay && !alternate && !c.reconciling &&
			     previousReply && !g_slotPoweredOff[k] && !peers &&
			     !probe && c.stage != ExchangeStage::Peer &&
			     !g_channelLock && !g_rfChGroupActive &&
			     g_rfChHandoffState == RF_CH_IDLE &&
			     timeline.ready && timeline.home == c.channel &&
			     !engine.hunt.active();
	const bool hold = timeline.evidence.observe(
		crcPolicy(), millis(), badHome, updated,
		engine.search[k].missing && !engine.search[k].expired);
	if (relay && (updated || accepted))
		engine.search[k].clear();
	if (!relay) {
		engine.search[k].observed(c.channel, r.launchUs,
					  updated || accepted || hold);
		if (c.reconciling) {
			if (c.stage == ExchangeStage::Retry)
				++timeline.moves.probes;
			engine.hunt.observe(k, c.physical, updated);
		}
	}
	if (!alternate &&
	    (c.stage == ExchangeStage::Poll || c.stage == ExchangeStage::Peer))
		timeline.primary(c.channel, r.launchUs, updated);
	if (!relay && c.sampleArm)
		timeline.retryResult(c.sampleArm, c.channel, r.launchUs,
				     accepted, updated);
	if (updated || accepted)
		timeline.lastRxUs = r.receivedUs;
	auto &path = transport::scheduler().link[k];
	if (!relay || updated || accepted) {
		transport::stats().slot[k].attempt(
			r.launchUs, r.receivedUs, millis(), c.channel,
			r.reply == POLL_MISS, r.reply == POLL_BAD_CRC,
			accepted || updated, updated,
			c.stage == ExchangeStage::Retry, g_rfChGroupActive);
		path.observe(millis(), updated, accepted,
			     c.stage == ExchangeStage::Retry);
	}
	radioBeat(2, k, attemptChannel(c), updated);
	if (!empty && !relay && !alternate && !c.reconciling)
		observeRadio(k, c.channel, updated,
			     c.stage == ExchangeStage::Retry, millis());
	if (updated)
		switchProCapture(k, r.receivedUs);
	if (!alternate && !c.reconciling && c.opcode == 0xe3)
		rfLinkQualityNotePoll(k, got != 0 || empty);
	if (relay) {
		closeAsync();
		return;
	}
	if (!empty && (updated || accepted))
		timeline.connected(
			c.channel,
			!previousReply ||
				(uint32_t)(millis() - previousReply) >= 500u);
	const bool live = !g_slotPoweredOff[k] && g_connReplyMs[k] &&
			  millis() - g_connReplyMs[k] < 300u;
	link4Attempt(k, c.channel, r.reply == POLL_MISS,
		     r.reply == POLL_BAD_CRC, c.stage == ExchangeStage::Retry,
		     g_rfHopInputReportSeq[k] != seq, millis(), r.rssi);
	if (!empty && c.stage == ExchangeStage::Retry && !alternate &&
	    !c.firstBackup && !c.reconciling)
		policy.retry.observe(c.retryOffset / 500u,
				     g_rfHopInputReportSeq[k] != seq);
	const bool extra = !g_slotPoweredOff[k] && path.extraRetry(millis());
	const bool retryable = live || extra ||
			       (c.reconciling && !g_slotPoweredOff[k]);
	const uint32_t retryBudget = 1650u + 4u * (c.pollLength - 1u);
	if (!empty && !got && retryable && !peers &&
	    (c.stage == ExchangeStage::Poll ||
	     c.stage == ExchangeStage::Peer) &&
	    pollEngineRoom(retryBudget)) {
		uint16_t offset = (policy.flags & spectrum::Timing) ?
					  policy.retry.next(r.launchUs) :
					  0;
		while (offset && !pollEngineRoom(retryBudget + offset))
			offset -= 500;
		c.retryOffset = offset;
	}
	const bool solo = c.stage == ExchangeStage::Poll && !probe;
	if (!adaptive::engine().move.sending() && !peers &&
	    c.retry(got || empty, retryable,
		    pollEngineRoom(retryBudget + c.retryOffset))) {
		if (!live)
			++transport::stats().urgent;
		startAsyncPoll();
		return;
	}
	if (live && !engine.hunt.active() && !g_rfChGroupActive &&
	    c.opcode == 0xe3)
		adaptive::engine().result(k, c.channel, updated || accepted,
					  c.stage == ExchangeStage::Retry,
					  alternate, millis(), c.firstBackup,
					  empty);
	if (got)
		++g_chF1[0];
	c.recovery = pollEngineFinish(k, empty || g_stF1[k] != before);
	// Expedite session advertisement after a burst. Preserve the
	// 4 ms schedule and leave room for retries while reacquiring.
	if (c.recovery)
		g_lastSessBeacon = millis() - 25u;
	if (!c.combined && !c.reconciling && live &&
	    (updated || !path.priority()) &&
	    pollEngineRoom(peers ? 2950u : 1300u)) {
		rfConnQueueHapticRelay();
		uint8_t payload[RELAY_FRAME_SIZE];
		const uint8_t len = rfTakeRelay(payload, true);
		if (len) {
			c.opcode = payload[0];
			c.stage = ExchangeStage::Relay;
			if (pollAsyncArm(c, payload, len)) {
				radioBeat(7, k, c.channel, false);
				++g_stRelay[k];
				return;
			}
			link3Fault(k);
		}
	}
	// Announce the entire map even when the primary is unchanged. Leave
	// room for the normal E3 cadence and never displace a pending relay.
	if (!empty && !engine.hunt.active() && solo && !peers &&
	    c.stage == ExchangeStage::Poll && (updated || accepted) && live &&
	    !g_channelLock && !g_rfChGroupActive &&
	    g_rfChHandoffState == RF_CH_IDLE && timeline.due(millis()) &&
	    pollEngineRoom(1700u)) {
		uint8_t map[] = { 0xe4, c.channel, 2, 80 };
		c.stage = ExchangeStage::Map;
		// Proteus announces v1 once. Its reply can arrive on a later
		// poll and must never be counted as an E4 confirmation.
		uint8_t version[] = { 0xe7, 0, 1 };
		bool announce = !timeline.versionSent;
		c.opcode = announce ? 0xe7 : 0xe4;
		c.pid = g_pollPid[k]++;
		if (pollAsyncArm(c, announce ? version : map,
				 announce ? sizeof version : sizeof map)) {
			if (announce)
				timeline.announced();
			else
				timeline.started(millis());
			radioBeat(5, k, c.channel, false);
			return;
		}
		link3Fault(k);
		closeAsync(true);
		return;
	}
	closeAsync();
}

// "Cold" means the slot WAS connected but has been silent for > SLOT_COLD_MS; slots that have never
// replied stay warm so new controllers can connect at any time after boot. Cold slots retry every
// SLOT_COLD_RETRY_MS.
static void rfConnStep()
{
	int firstUsed = -1;
	unsigned bonds = 0;
	uint8_t saved = 0;
	for (int k = 0; k < NSLOT; k++)
		if (g_slot[k].used) {
			if (!bonds)
				firstUsed = k;
			saved |= 1u << k;
			++bonds;
		}
	if (firstUsed < 0) {
		pollEngineSelect(false, g_usbMode == MODE_SW_PRO);
		g_curSlot = -1;
		return;
	}

	uint8_t ch = g_sessCh;
	const bool strict = strictSwitchPolling();
	// Optional legacy announcement. D negotiates separately before E4.
	if (g_connSt == 0) {
		for (int k = 0; k < NSLOT; ++k) {
			pollIds[k] = PollIdGuard();
			adaptive::engine().resetHistory(k);
		}
		g_curSlot = firstUsed;
		if (g_e7announce && !strict) {
			uint8_t p[3] = { 0xE7, 0x00, g_e7b };
			rfConnTx(ch, 0x01, p, 3);
			if (++g_connStep >= 4) {
				g_connSt = 1;
				g_connStep = 0;
				Serial.println(
					"# CONN: awake announced -> polling");
			}
		} else {
			// real-puck path: straight to the bare-E3 poll loop, no E7
			g_connSt = 1;
			g_connStep = 0;
		}
		return;
	}

	uint32_t nowUs = strict && pollSurveyClock() ? pollAsyncClock() :
						       firmwareMicros();
	// Channel transitions require input on the target channel to
	// confirm the move. D continues there after any quiet dwell.
	const bool compatible = g_rfHost && g_pollUs == PollPlan::period &&
				!g_e7announce && !g_pollGet && g_e3mode == 1 &&
				g_mode == RADIO_MODE_MODE_Ble_2Mbit &&
				g_pcnf0 == 0x00030008UL &&
				g_pcnf1 == 0x01040060UL && g_crccnf == 2;
	const bool pro = g_usbMode == MODE_SW_PRO;
	const PollMode engine =
		pollEngineSelect(pro && compatible && strict, pro);
	if (!pollEngineDue(nowUs - g_lastPollUs))
		return;
	{
		// Cycle period stat: time between gate fires (= each slot's poll period, intended g_pollUs).
		static uint32_t lastCycleUs = 0;
		if (lastCycleUs) {
			g_pollDtSum += (uint32_t)(nowUs - lastCycleUs);
			g_pollDtCnt++;
		}
		lastCycleUs = nowUs;
	}
	g_lastPollUs += g_pollUs;
	if (engine == POLL_ASYNC ||
	    (uint32_t)(nowUs - g_lastPollUs) >= (uint32_t)g_pollUs)
		g_lastPollUs = nowUs; // catch-up reset when a cycle overran

	unsigned long nowMs = millis();

	// Return before the blocking multi-controller loop. Starting a
	// second exchange there would overwrite the first DMA buffer.
	if (engine == POLL_ASYNC) {
		uint8_t live = 0;
		for (int k = 0; k < NSLOT; ++k) {
			if (!g_slotPoweredOff[k] && g_connReplyMs[k] &&
			    PollCycle::focus(nowMs - g_connReplyMs[k]))
				live |= 1u << k;
			else
				pollIds[k] = PollIdGuard();
		}
		if (!seeded) {
			seeded = true;
			if (radioMemory.version && radioMemory.slot < NSLOT)
				leaders.cursor = radioMemory.slot;
		}
		const int k = leaders.pick(saved, live);
		if (k < 0)
			return;
		g_curSlot = k;
		primary = k;
		probe = 0;
		peers = (saved & live) & ~(1u << k);
		// Probe a silent bond only after a healthy primary got its turn.
		if (!adaptive::engine().hunt.active() && live &&
		    (saved & ~live) && nowMs - probedAt >= 160u &&
		    transport::scheduler().link[k].state ==
			    transport::State::Healthy &&
		    !g_rfChGroupActive) {
			int other = probeOrder.pick(saved & ~live, 0);
			probe = 1u << other;
			probedAt = nowMs;
		}
		g_slotLastAttemptMs[k] = nowMs;
		exchange.begin(k, ch, g_pollPid[k]++, g_rfHopInputReportSeq[k],
			       g_stF1[k]);
		startAsyncPoll();
		return;
	}

	// The sequence snapshot spans both transfers. A relay may
	// return the only fresh input of a cycle, in either order.
	auto doPoll = [&](int k) {
		const uint32_t seq = g_rfHopInputReportSeq[k];
		const uint32_t f1 = g_stF1[k];
		g_slotLastAttemptMs[k] = nowMs;
		g_curSlot = k;
		// re-assert awake/version every 32 polls (legacy; real puck never sends E7 -- gated by g_e7announce)
		if (g_e7announce && (g_connPoll & 0x1F) == 0) {
			uint8_t pa[3] = { 0xE7, 0x00, g_e7b };
			rfConnTx(ch, 0x01, pa, 3, 600);
		}
		const uint8_t pidv = g_pollPid[k]++;
		auto relay = [&]() {
			rfConnQueueHapticRelay();
			if (rfConnFlushRelay(ch, relayS1(pidv)))
				g_stRelay[k]++;
		};
		relay();
		uint8_t s1 = (g_e3mode == 1) ? pollS1(pidv) :
			     (g_e3mode == 2) ? (uint8_t)((pidv & 3) << 1) :
					       0x07;
		bool recovery = false;
		uint8_t rx;
		if (g_pollGet) {
			// legacy: E3 + TLV [len=02][subtype=01 GET][id=0x45][param]
			uint8_t p[5] = { 0xE3, 0x02, 0x01, 0x45, g_getParam };
			rx = rfConnTx(ch, s1, p, 5);
		} else {
			// real puck: BARE E3 (just the opcode) -- the controller streams F1 to any E3 ack
			uint8_t p[1] = { 0xE3 };
			rx = rfConnTx(ch, s1, p, 1);
			// One retransmit for a slot that was just replying: a
			// weak link loses replies, not the session. Skipped for
			// absent slots and when it would overrun the poll cycle.
			if (!rx && g_connReplyMs[k] &&
			    millis() - g_connReplyMs[k] < 300u &&
			    (uint32_t)(firmwareMicros() - nowUs) + g_rxWin +
					    700u <
				    (uint32_t)g_pollUs)
				rx = rfConnTx(ch, s1, p, 1);
		}
		if (rx)
			g_chF1[0]++;
		finishCycle(k, ch, engine, seq, f1, recovery);
	};

	bool linkUp = anySlotLinkUp();
	if (!linkUp) {
		// (RE)ACQUIRE MODE -- nothing is linked. Poll used slots to catch a (re)connecting controller fast,
		// but ROUND-ROBIN: exactly ONE slot per cycle, so radio duty stays bounded to a single ~g_rxWin no-reply
		// wait per cycle no matter how many bonds are absent.
		//
		// Why not poll every absent slot per cycle: doing so was the fix for the solid-light reconnect livelock
		// (a slot silent > SLOT_COLD_MS had dropped to a 2s poll that kept missing the controller's re-adopt
		// window), BUT with two bonds absent it put TWO full ~g_rxWin no-reply waits + the every-loop beaconing
		// on every cycle -- a radio-duty spike that starved loop()/USB into a watchdog reset. The puck then
		// re-enumerated on every disconnect, so Steam saw a "new controller" and popped its setup wizard every
		// time. One slot per cycle keeps acquire snappy (N bonds => each polled at 250/N Hz, still far faster
		// than the old 2s cold cadence) while capping duty. A single used slot is still polled every cycle.
		static int acqIdx = 0;
		for (int n = 0; n < NSLOT; n++) {
			int k = (acqIdx + n) % NSLOT;
			if (g_slot[k].used) {
				acqIdx = (k + 1) % NSLOT;
				doPoll(k);
				break;
			}
		}
	} else {
		// CONNECTED -- at least one controller is live. Poll every WARM slot per cycle (all bonded controllers
		// at full rate -- the real puck services them all per cycle), and throttle the SILENT ones so they don't
		// steal reply windows from the live controller(s) (the issue-#72 radio-duty concern):
		//   - "cold": WAS connected but silent > SLOT_COLD_MS (controller powered off / out of range);
		//   - "quiet": briefly silent (fade) -> back off to SLOT_QUIET_RETRY_MS until it recovers or goes cold;
		//   - "phantom": NEVER replied while another controller is live (e.g. a stale bond from a cloned backup).
		for (int k = 0; k < NSLOT; k++) {
			if (!g_slot[k].used)
				continue;
			bool everReplied = g_connReplyMs[k] != 0;
			unsigned long silentMs =
				everReplied ? (nowMs - g_connReplyMs[k]) : 0;
			bool cold = everReplied && silentMs > SLOT_COLD_MS;
			bool quiet = everReplied && !cold &&
				     (silentMs > SLOT_QUIET_MS ||
				      (g_slotPoweredOff[k] && silentMs > 300u));
			bool phantom = !everReplied;
			unsigned long retry = (cold || phantom) ?
						      SLOT_COLD_RETRY_MS :
					      quiet ? SLOT_QUIET_RETRY_MS :
						      0;
			if (retry && nowMs - g_slotLastAttemptMs[k] < retry)
				continue;
			doPoll(k);
		}
	}
}
