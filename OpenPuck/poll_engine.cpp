// TIMER1 sets the cadence. PPI launches radio work and bounds its duration.
// D consumes the interrupt mailbox outside the USB stack.
#include "poll_engine.h"
#include "config.h"
#include "radio.h"
#include <string.h>
#include "radio_scheduler.h"
#include "radio_hal.h"

namespace
{
// The bare-metal build uses TIMER2 for boot metadata, TIMER3 for the
// journal and TIMER4 for diagnostics. TIMER1 belongs only to this module.
constexpr unsigned turn = 8, launch = 9, group = 5;
constexpr uint32_t turnBit = 1u << turn, launchBit = 1u << launch;
PollPlan plan;

PollRecovery asyncHealth;
PollMode active;
bool clockStarted;
uint32_t lastArmMs;

uint32_t ticks()
{
	NRF_TIMER1->TASKS_CAPTURE[1] = 1;
	return NRF_TIMER1->CC[1];
}

// micros() either steps by ~977 us or wraps at 2^26 us on this
// core. Use the full-width timer for sub-ms deadlines, with an
// independent guard so a stopped TIMER1 cannot wedge the USB loop.
struct RadioWait {
	const uint32_t wall = millis();
	const uint32_t start = ticks();

	bool pending(uint32_t limit) const
	{
		if (ticks() - start >= limit)
			return false;
		return millis() - wall < 4u;
	}
};

constexpr uint32_t extraMask = 7u << 12;
constexpr uint32_t savedUs = 1000;
bool measuring;
uint32_t packetConfig;

bool addressResourcesFree()
{
	if ((NRF_PPI->CHEN & extraMask) || NRF_PPI->CHG[3] || NRF_PPI->CHG[4])
		return false;
	for (unsigned i = 0; i < 6; ++i)
		if (NRF_PPI->CHG[i] & extraMask)
			return false;
	for (unsigned i = 12; i <= 14; ++i)
		if (NRF_PPI->CH[i].EEP || NRF_PPI->CH[i].TEP ||
		    NRF_PPI->FORK[i].TEP)
			return false;
	return true;
}

bool resourcesFree()
{
	const uint32_t mask = turnBit | launchBit | (3u << 10);
	if ((NRF_PPI->CHEN & mask) || NRF_PPI->CHG[group])
		return false;
	for (unsigned i = 0; i < 6; ++i)
		if (NRF_PPI->CHG[i] & mask)
			return false;
	for (unsigned i = turn; i <= 11u; ++i)
		if (NRF_PPI->CH[i].EEP || NRF_PPI->CH[i].TEP ||
		    NRF_PPI->FORK[i].TEP)
			return false;
	return true;
}

bool startClock()
{
	if (clockStarted)
		return true;
	// nRF52840 resets PRESCALER to 4 even on an unused TIMER.
	if (NRF_TIMER1->INTENSET || NRF_TIMER1->SHORTS || NRF_TIMER1->MODE ||
	    NRF_TIMER1->PRESCALER != 4 || NRF_TIMER1->BITMODE)
		return false;
	NRF_TIMER1->BITMODE = TIMER_BITMODE_BITMODE_32Bit;
	NRF_TIMER1->PRESCALER = 4;
	NRF_TIMER1->TASKS_CLEAR = 1;
	NRF_TIMER1->TASKS_START = 1;
	clockStarted = true;
	return true;
}

void release()
{
	NRF_PPI->CHENCLR = turnBit | launchBit | (3u << 10) |
			   (measuring ? extraMask : 0);
	__DSB();
	NRF_PPI->CHG[group] = 0;
	if (measuring) {
		NRF_PPI->CHG[3] = 0;
		NRF_PPI->CHG[4] = 0;
	}
	for (unsigned i = turn; i <= (measuring ? 14u : 11u); ++i) {
		NRF_PPI->CH[i].EEP = 0;
		NRF_PPI->CH[i].TEP = 0;
		NRF_PPI->FORK[i].TEP = 0;
	}
	measuring = false;
	NRF_RADIO->SHORTS = 0;
	if (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled) {
		NRF_RADIO->EVENTS_DISABLED = 0;
		NRF_RADIO->TASKS_DISABLE = 1;
		const RadioWait stop;
		while (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled &&
		       stop.pending(250u)) {
		}
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->PCNF1 = packetConfig;
	NRF_RADIO->PACKETPTR = (uintptr_t)rfrx;
}
}

void pollEngineReset()
{
	transport::scheduler().reset();

	asyncHealth = PollRecovery();
	plan.valid = false;
	active = POLL_CONTROL;
}

uint8_t pollEngineStatus()
{
	const PollMode selected = pollMode(cfgExtRead(CFG_EXT_ENGINE));
	return selected == POLL_ASYNC ? asyncHealth.status() : 64u;
}
PollMode pollEngineSelect(bool eligible, bool switchPro)
{
	active = switchPro &&
				 pollMode(cfgExtRead(CFG_EXT_ENGINE)) ==
					 POLL_ASYNC &&
				 !transport::scheduler().tripped ?
			 POLL_ASYNC :
			 POLL_CONTROL;
	asyncHealth.paused = !eligible;
	if (active == POLL_CONTROL || !eligible)
		plan.valid = false;
	return active;
}
bool pollEngineDue(uint32_t elapsedUs)
{
	if (active == POLL_CONTROL)
		return elapsedUs >= g_pollUs;
	if (!asyncHealth.ready(millis()))
		return false;
	// Restart even when TIMER1 was frozen during the previous transaction.
	if (millis() - lastArmMs > 8u)
		plan.valid = false;
	return plan.ready(ticks(), PollPlan::asyncLead);
}
bool pollEngineRoom(uint32_t budgetUs)
{
	return active == POLL_ASYNC && !asyncHealth.backoff &&
	       plan.room(ticks(), budgetUs);
}
bool pollEngineFinish(uint8_t slot, bool replied)
{
	return asyncHealth.finish(slot, replied);
}
namespace
{
ReplyWindow window3;
uint32_t slip3;
bool armed3;

void wire3(unsigned channel, volatile uint32_t *event, volatile uint32_t *task)
{
	NRF_PPI->CH[channel].EEP = (uintptr_t)event;
	NRF_PPI->CH[channel].TEP = (uintptr_t)task;
}
}

// Adafruit micros() can be DWT->CYCCNT / 64 and wrap after
// 2^26 us. Keep absolute USB deadlines and RF samples in TIMER1.
uint32_t pollLaunchEstimate()
{
	auto copy = plan;
	return copy.schedule(ticks(), PollPlan::asyncLead);
}
uint32_t pollAsyncClock()
{
	return ticks();
}

bool pollSurveyClock()
{
	return !armed3 && startClock();
}

bool pollAsyncSelected()
{
	return active == POLL_ASYNC && clockStarted && !asyncHealth.backoff &&
	       !asyncHealth.paused;
}

bool pollAsyncArm(const PollCycle &c, const uint8_t *data, uint8_t len)
{
	if (armed3 || active != POLL_ASYNC || !asyncHealth.ready(millis()))
		return false;
	if (!len || len > 96 || c.slot >= 4 ||
	    NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled ||
	    !resourcesFree() || !transport::mailbox.available() ||
	    !startClock()) {
		asyncHealth.fault(millis());
		transport::scheduler().fault(4);
		plan.valid = false;
		return false;
	}
	// Resume an owned timer after a watchdog timeout. Never clear
	// the shared time base or change a peripheral owned elsewhere.
	if (asyncHealth.backoff)
		NRF_TIMER1->TASKS_START = 1;
	const bool txOnly = c.stage == ExchangeStage::Beacon,
		   scan = c.stage == ExchangeStage::Survey;
	const bool turnRx = !txOnly && !scan;
	rfConfigIdle(c.channel);
	// Only this in-place transaction owns the enlarged DMA buffer.
	static_assert(sizeof(rfrx) >= replyFrame::maximum + 2, "RX DMA size");
	packetConfig = NRF_RADIO->PCNF1;
	if (turnRx && packetConfig == 0x01040060u)
		NRF_RADIO->PCNF1 = 0x01040000u | replyFrame::maximum;
	if (!scan && NRF_RADIO->PCNF0 == 0x00030008u)
		NRF_RADIO->PCNF0 = 0x01030008u;
	if (c.stage == ExchangeStage::Discovery)
		rfSetAddr(g_rfBase, g_rfPrefix);
	else
		rfSetAddr(g_sessBase[c.slot], g_sessPrefix[c.slot]);
	rfrx[0] = len;
	rfrx[1] = (txOnly || c.stage == ExchangeStage::Discovery) ? c.pid :
								    c.tag();
	memcpy(rfrx + 2, data, len);
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk |
			    RADIO_SHORTS_END_DISABLE_Msk |
			    RADIO_SHORTS_ADDRESS_RSSISTART_Msk |
			    RADIO_SHORTS_DISABLED_RSSISTOP_Msk;
	NRF_RADIO->EVENTS_RSSIEND = 0;
	NRF_RADIO->EVENTS_CRCOK = 0;
	NRF_RADIO->EVENTS_CRCERROR = 0;
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->EVENTS_END = 0;

	// The first DISABLED starts RX and disconnects itself. END
	// captures TX then RX time. CC2 closes a silent RX even if the
	// USB task is preempted. Completion IRQ only posts the mailbox.
	if (turnRx) {
		NRF_PPI->CHG[group] = turnBit;
		wire3(turn, &NRF_RADIO->EVENTS_DISABLED,
		      &NRF_RADIO->TASKS_RXEN);
		NRF_PPI->FORK[turn].TEP =
			(uintptr_t)&NRF_PPI->TASKS_CHG[group].DIS;
	}
	wire3(launch, &NRF_TIMER1->EVENTS_COMPARE[0],
	      scan ? &NRF_RADIO->TASKS_RXEN : &NRF_RADIO->TASKS_TXEN);
	wire3(10, &NRF_TIMER1->EVENTS_COMPARE[2], &NRF_RADIO->TASKS_DISABLE);
	if (scan) {
		NRF_RADIO->EVENTS_READY = 0;
		NRF_RADIO->EVENTS_RSSIEND = 0;
		NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;
		wire3(11, &NRF_RADIO->EVENTS_READY,
		      &NRF_RADIO->TASKS_RSSISTART);
	} else
		wire3(11, &NRF_RADIO->EVENTS_END,
		      &NRF_TIMER1->TASKS_CAPTURE[3]);
	// Reuse CC0 only after the TX launch channel disconnects. Keep
	// TX ADDRESS and TX END away from both captures until DISABLED.
	measuring = c.measureAddress &&
		    (c.stage == ExchangeStage::Poll ||
		     c.stage == ExchangeStage::Peer) &&
		    data[0] == 0xe3 && addressResourcesFree();
	const bool gate = measuring && c.gateAddress;
	if (measuring) {
		NRF_PPI->CHG[group] = turnBit | launchBit | (1u << 14);
		NRF_PPI->CHG[4] = (1u << 11) | (1u << 12);
		NRF_PPI->CHG[3] = transport::gateBit;
		wire3(14, &NRF_RADIO->EVENTS_DISABLED,
		      &NRF_PPI->TASKS_CHG[4].EN);
		wire3(12, &NRF_RADIO->EVENTS_ADDRESS,
		      &NRF_PPI->TASKS_CHG[3].DIS);
		NRF_PPI->FORK[12].TEP =
			(uintptr_t)&NRF_TIMER1->TASKS_CAPTURE[0];
		if (gate)
			wire3(13, &NRF_TIMER1->EVENTS_COMPARE[3],
			      &NRF_RADIO->TASKS_DISABLE);
	}
	const uint32_t span =
		scan   ? 180u :
		txOnly ? 400u :
		c.stage == ExchangeStage::Handoff ?
			 2650u :
		c.stage == ExchangeStage::Discovery ?
			 1000u :
			 112u + 4u * len +
				 (c.stage == ExchangeStage::Relay ? 750u :
								    1200u);
	const bool main = c.stage == ExchangeStage::Poll;
	window3.armedMs = millis();
	if (main)
		lastArmMs = window3.armedMs;
	const uint32_t mask = __get_PRIMASK();
	__disable_irq();
	const uint32_t now = ticks();
	const uint32_t target = plan.next;
	const bool tracked = plan.valid;
	window3.launch = main ? plan.schedule(now, PollPlan::asyncLead) :
				now + PollPlan::guard +
					 (c.stage == ExchangeStage::Retry ?
						  c.retryOffset :
						  0);
	window3.deadline = window3.launch + span;
	NRF_TIMER1->CC[0] = window3.launch;
	NRF_TIMER1->CC[2] = window3.deadline;
	if (measuring) {
		// Allow 200 us after the TX allowance to acquire an address.
		// The independent CC2 remains armed for truncated payloads.
		NRF_TIMER1->CC[3] = window3.deadline - savedUs;
		NRF_TIMER1->EVENTS_COMPARE[3] = 0;
	}
	NRF_TIMER1->EVENTS_COMPARE[0] = 0;
	NRF_TIMER1->EVENTS_COMPARE[2] = 0;
	__DMB();
	transport::mailbox.open(txOnly, scan, gate);
	NRF_PPI->CHENSET = (turnRx ? turnBit : 0u) | launchBit | (1u << 10) |
			   (measuring ? (1u << 14) : (1u << 11)) |
			   (gate ? transport::gateBit : 0);
	__DSB();
	__set_PRIMASK(mask);
	slip3 = main && tracked ? window3.launch - target : 0;
	armed3 = true;
	return true;
}

bool pollAsyncRead(ExchangeResult &result)
{
	if (!armed3)
		return false;
	auto &box = transport::mailbox;
	const uint32_t now = ticks();
	const bool expired = (int32_t)(now - window3.deadline) >= 200 ||
			     millis() - window3.armedMs >= 6u;
	if (!box.complete && !expired)
		return false;
	box.close();
	__DMB();
	const bool irq = box.complete;
	// A delayed IRQ must not manufacture a link failure. Recheck the
	// latched events once after the independent deadline.
	if (!irq)
		box.capture();
	const bool idle = NRF_RADIO->STATE == RADIO_STATE_STATE_Disabled;
	const bool launched = NRF_TIMER1->EVENTS_COMPARE[0];
	const bool turned = box.txOnly || box.survey ||
			    !(NRF_PPI->CHEN & turnBit);
	const bool ended = box.survey || NRF_RADIO->EVENTS_END;
	result.rssi = box.crc && NRF_RADIO->EVENTS_RSSIEND ?
			      NRF_RADIO->RSSISAMPLE & 127u :
			      0;
	result.measured = measuring;
	result.gated = box.gated;
	result.early = box.earlyTimeout() && !box.crc;
	result.addressUs =
		measuring && box.crc ? NRF_TIMER1->CC[0] - window3.launch : 0;
	const bool timeout = NRF_TIMER1->EVENTS_COMPARE[2] || result.early;
	const bool failed = !launched || !turned || !idle || !ended ||
			    (!box.txOnly && !box.crc && !timeout);
	if (irq)
		++transport::stats().irq;
	else
		++transport::stats().watchdog;
	result.launchUs = window3.launch;
	result.receivedUs =
		box.crc ? box.end :
			  window3.deadline - (result.early ? savedUs : 0);
	if (box.survey)
		NRF_RADIO->TASKS_RSSISTOP = 1;
	release();
	__DMB();
	armed3 = false;
	result.fault = failed || NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled;
	result.slipUs = slip3;
	result.reply = result.fault || !box.complete ? POLL_MISS :
		       box.crc == 2		     ? POLL_RECEIVED :
		       box.crc == 1		     ? POLL_BAD_CRC :
						       POLL_MISS;
	if (result.fault) {
		asyncHealth.fault(millis());
		plan.valid = false;
		transport::scheduler().fault(!launched ? 1 : !turned ? 2 : 3);
	} else {
		asyncHealth.backoff = 0;
		transport::scheduler().fault(0);
	}
	return true;
}
