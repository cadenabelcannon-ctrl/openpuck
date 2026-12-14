// E3 exchanges for one connected Switch Pro controller. B and C
// finish synchronously. D returns control to the USB scheduler while
// the timer, PPI and radio own one transaction at a time.
#include "poll_engine.h"
#include "config.h"
#include "radio.h"
#include <string.h>

namespace
{
// The bare-metal build uses TIMER2 for boot metadata, TIMER3 for the
// journal and TIMER4 for diagnostics. TIMER1 belongs only to this module.
constexpr unsigned turn = 8, launch = 9, group = 5;
constexpr uint32_t turnBit = 1u << turn, launchBit = 1u << launch;
PollPlan plan;
PollHealth health;
Link3Recovery asyncHealth;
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
		if (millis() - wall < 4u)
			return true;
		health.fallback = true;
		return false;
	}
};

bool resourcesFree(bool timed, bool async = false)
{
	const uint32_t mask = turnBit | (timed ? launchBit : 0) |
			      (async ? (3u << 10) : 0);
	if ((NRF_PPI->CHEN & mask) || NRF_PPI->CHG[group])
		return false;
	for (unsigned i = 0; i < 6; ++i)
		if (NRF_PPI->CHG[i] & mask)
			return false;
	for (unsigned i = turn; i <= (async ? 11u : timed ? launch : turn); ++i)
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

void release(bool timed, bool async = false)
{
	NRF_PPI->CHENCLR = turnBit | (timed ? launchBit : 0) |
			   (async ? (3u << 10) : 0);
	__DSB();
	NRF_PPI->CHG[group] = 0;
	for (unsigned i = turn; i <= (async ? 11u :
				      timed ? launch :
					      turn);
	     ++i) {
		NRF_PPI->CH[i].EEP = 0;
		NRF_PPI->CH[i].TEP = 0;
		NRF_PPI->FORK[i].TEP = 0;
	}
	NRF_RADIO->SHORTS = 0;
	if (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled) {
		NRF_RADIO->EVENTS_DISABLED = 0;
		NRF_RADIO->TASKS_DISABLE = 1;
		const RadioWait stop;
		while (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled &&
		       stop.pending(250u)) {
		}
		if (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled)
			health.fallback = true;
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->PACKETPTR = (uintptr_t)rfrx;
}
}

void pollEngineReset()
{
	health = PollHealth();
	asyncHealth = Link3Recovery();
	plan.valid = false;
	active = POLL_CONTROL;
}

uint8_t pollEngineStatus()
{
	const PollMode selected = pollMode(cfgExtRead(CFG_EXT_ENGINE));
	return selected == POLL_ASYNC ? asyncHealth.status() :
					health.status(selected);
}

PollMode pollEngineSelect(bool eligible, bool switchPro)
{
	const PollMode selected = pollMode(cfgExtRead(CFG_EXT_ENGINE));
	if (selected == POLL_ASYNC && switchPro) {
		active = POLL_ASYNC;
		asyncHealth.paused = !eligible;
		if (!eligible)
			plan.valid = false;
		return active;
	}
	eligible = eligible && selected != POLL_ASYNC;
	active = eligible && health.available() ? selected : POLL_CONTROL;
	if (active != POLL_CONTROL && !startClock()) {
		health.fallback = true;
		active = POLL_CONTROL;
	}
	if (active != POLL_TIMED && active != POLL_ASYNC)
		plan.valid = false;
	if (!eligible)
		health.missed = 0;
	return active;
}

bool pollEngineDue(uint32_t elapsedUs)
{
	if (active == POLL_ASYNC && !asyncHealth.ready(millis()))
		return false;
	if ((active != POLL_TIMED && active != POLL_ASYNC) || !plan.valid)
		return elapsedUs >= g_pollUs;
	// If the hardware clock stalls, the independent loop clock
	// must still allow ordinary polls to resume.
	if (millis() - lastArmMs > 8u)
		plan.valid = false;
	return plan.ready(ticks(), active == POLL_ASYNC ? PollPlan::asyncLead :
							  PollPlan::lead);
}

bool pollEngineRoom(uint32_t budgetUs)
{
	if (active == POLL_ASYNC ? asyncHealth.backoff != 0 : health.fallback)
		return false;
	return plan.room(ticks(), budgetUs);
}

bool pollEngineFinish(uint8_t slot, bool replied)
{
	return active == POLL_ASYNC ? asyncHealth.finish(slot, replied) :
				      health.finish(slot, replied);
}

void pollEngineControl(uint8_t slot, bool fresh)
{
	health.control(slot, fresh);
}

PollReply pollEngineExchange(uint8_t s1, uint32_t window, bool retry)
{
	const bool timed = active == POLL_TIMED && !retry;
	if (health.fallback || !resourcesFree(timed) ||
	    NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled) {
		health.fallback = true;
		return POLL_MISS;
	}

	// EasyDMA reads the three TX bytes first. Only the return packet
	// overwrites them, so PACKETPTR never races RX ramp-up.
	rfrx[0] = 1;
	rfrx[1] = s1;
	rfrx[2] = 0xE3;
	NRF_RADIO->PACKETPTR = (uintptr_t)rfrx;
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk |
			    RADIO_SHORTS_END_DISABLE_Msk |
			    RADIO_SHORTS_ADDRESS_RSSISTART_Msk |
			    RADIO_SHORTS_DISABLED_RSSISTOP_Msk;
	NRF_RADIO->EVENTS_CRCOK = 0;
	NRF_RADIO->EVENTS_CRCERROR = 0;
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->EVENTS_END = 0;

	// Turn exactly once. A persistent DISABLED_RXEN shortcut could
	// start a second RX and overwrite the first packet during a USB IRQ.
	NRF_PPI->CHG[group] = turnBit;
	NRF_PPI->CH[turn].EEP = (uintptr_t)&NRF_RADIO->EVENTS_DISABLED;
	NRF_PPI->CH[turn].TEP = (uintptr_t)&NRF_RADIO->TASKS_RXEN;
	NRF_PPI->FORK[turn].TEP = (uintptr_t)&NRF_PPI->TASKS_CHG[group].DIS;
	__DMB();
	NRF_PPI->CHENSET = turnBit;
	const RadioWait armed;
	if (timed) {
		lastArmMs = armed.wall;
		NRF_PPI->CH[launch].EEP =
			(uintptr_t)&NRF_TIMER1->EVENTS_COMPARE[0];
		NRF_PPI->CH[launch].TEP = (uintptr_t)&NRF_RADIO->TASKS_TXEN;
		// Protect only the compare programming against preemption.
		const uint32_t mask = __get_PRIMASK();
		__disable_irq();
		NRF_TIMER1->CC[0] = plan.schedule(ticks());
		NRF_TIMER1->EVENTS_COMPARE[0] = 0;
		NRF_PPI->CHENSET = launchBit;
		__DSB();
		__set_PRIMASK(mask);
	} else {
		NRF_RADIO->TASKS_TXEN = 1;
	}

	while ((!NRF_RADIO->EVENTS_DISABLED || (NRF_PPI->CHEN & turnBit)) &&
	       armed.pending(900u)) {
	}
	if (!NRF_RADIO->EVENTS_DISABLED || (NRF_PPI->CHEN & turnBit)) {
		release(timed);
		health.fallback = true;
		return POLL_MISS;
	}
	// END and DISABLED are shared with TX. Only RX asserts a CRC event.
	const RadioWait listening;
	while (!NRF_RADIO->EVENTS_CRCOK && !NRF_RADIO->EVENTS_CRCERROR &&
	       listening.pending(window)) {
	}
	release(timed);
	__DMB();
	if (NRF_RADIO->EVENTS_CRCOK)
		return POLL_RECEIVED;
	return NRF_RADIO->EVENTS_CRCERROR ? POLL_BAD_CRC : POLL_MISS;
}

namespace
{
Link3Window window3;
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

bool pollAsyncArm(const Link3Cycle &c, const uint8_t *data, uint8_t len)
{
	if (armed3 || active != POLL_ASYNC || !asyncHealth.ready(millis()))
		return false;
	if (!len || len > 96 || c.slot >= 4 ||
	    NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled ||
	    !resourcesFree(true, true) || !startClock()) {
		asyncHealth.fault(millis());
		plan.valid = false;
		return false;
	}
	// Resume an owned timer after a watchdog timeout. Never clear
	// the shared time base or change a peripheral owned elsewhere.
	if (asyncHealth.backoff)
		NRF_TIMER1->TASKS_START = 1;
	rfConfigIdle(c.channel);
	rfSetAddr(g_sessBase[c.slot], g_sessPrefix[c.slot]);
	rfrx[0] = len;
	rfrx[1] = c.tag();
	memcpy(rfrx + 2, data, len);
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk |
			    RADIO_SHORTS_END_DISABLE_Msk |
			    RADIO_SHORTS_ADDRESS_RSSISTART_Msk |
			    RADIO_SHORTS_DISABLED_RSSISTOP_Msk;
	NRF_RADIO->EVENTS_CRCOK = 0;
	NRF_RADIO->EVENTS_CRCERROR = 0;
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->EVENTS_END = 0;

	// The first DISABLED starts RX and disconnects itself. END
	// captures TX then RX time. CC2 closes a silent RX even if the
	// USB task is preempted. No timer or radio IRQ touches the stack.
	NRF_PPI->CHG[group] = turnBit;
	wire3(turn, &NRF_RADIO->EVENTS_DISABLED, &NRF_RADIO->TASKS_RXEN);
	NRF_PPI->FORK[turn].TEP = (uintptr_t)&NRF_PPI->TASKS_CHG[group].DIS;
	wire3(launch, &NRF_TIMER1->EVENTS_COMPARE[0], &NRF_RADIO->TASKS_TXEN);
	wire3(10, &NRF_TIMER1->EVENTS_COMPARE[2], &NRF_RADIO->TASKS_DISABLE);
	wire3(11, &NRF_RADIO->EVENTS_END, &NRF_TIMER1->TASKS_CAPTURE[3]);

	// Fast ramp, framing and 4 us per byte on the fixed 2 Mbit PHY.
	const uint32_t span =
		112u + 4u * len + (c.stage == Link3Stage::Relay ? 400u : 1200u);
	const bool main = c.stage == Link3Stage::Poll;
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
					 (c.stage == Link3Stage::Retry ?
						  c.retryOffset :
						  0);
	window3.deadline = window3.launch + span;
	NRF_TIMER1->CC[0] = window3.launch;
	NRF_TIMER1->CC[2] = window3.deadline;
	NRF_TIMER1->EVENTS_COMPARE[0] = 0;
	NRF_TIMER1->EVENTS_COMPARE[2] = 0;
	__DMB();
	NRF_PPI->CHENSET = turnBit | launchBit | (3u << 10);
	__DSB();
	__set_PRIMASK(mask);
	slip3 = main && tracked ? window3.launch - target : 0;
	armed3 = true;
	return true;
}

bool pollAsyncRead(Link3Result &result)
{
	if (!armed3)
		return false;
	// Sample deadlines first. An interrupt between event reads and
	// the clock could otherwise turn an old snapshot into a fault.
	const uint32_t now = ticks();
	const uint32_t wall = millis();
	const bool launched = NRF_TIMER1->EVENTS_COMPARE[0];
	const bool turned = NRF_RADIO->EVENTS_DISABLED &&
			    !(NRF_PPI->CHEN & turnBit);
	const bool idle = NRF_RADIO->STATE == RADIO_STATE_STATE_Disabled;
	const bool ok = NRF_RADIO->EVENTS_CRCOK;
	const bool bad = NRF_RADIO->EVENTS_CRCERROR;
	const auto state =
		window3.inspect(now, wall, launched, turned, idle, ok || bad);
	if (state == Link3Window::Pending)
		return false;

	const uint32_t end = NRF_TIMER1->CC[3];
	// A timer timeout can disable a still-ramping TX. A TX END is
	// required before classifying a missing reply as ordinary RF loss.
	const bool failed = state == Link3Window::Fault ||
			    !NRF_RADIO->EVENTS_END;
	release(true, true);
	__DMB();
	armed3 = false;
	result.fault = failed || NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled;
	if (result.fault) {
		asyncHealth.fault(millis());
		plan.valid = false;
	} else {
		asyncHealth.backoff = 0;
	}
	result.slipUs = slip3;
	result.launchUs = micros() - (ticks() - window3.launch);
	result.receivedUs = end;
	result.reply = state != Link3Window::Reply || result.fault ? POLL_MISS :
		       ok ? POLL_RECEIVED :
			    POLL_BAD_CRC;
	return true;
}
