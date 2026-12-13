// E3 exchange for a single connected Switch Pro controller. Keep the
// synchronous radio ownership boundary used by beacons and E4 handoffs.
// No flash, USB calls, interrupt handlers or RTOS work in the turnaround.
#include "poll_engine.h"
#include "config.h"
#include "radio.h"

namespace
{
// The bare-metal build uses TIMER2 for boot metadata, TIMER3 for the
// journal and TIMER4 for diagnostics. TIMER1 belongs only to this module.
constexpr unsigned turn = 8, launch = 9, group = 5;
constexpr uint32_t turnBit = 1u << turn, launchBit = 1u << launch;
PollPlan plan;
PollHealth health;
PollMode active;
bool clockStarted;

uint32_t ticks()
{
	NRF_TIMER1->TASKS_CAPTURE[1] = 1;
	return NRF_TIMER1->CC[1];
}

bool resourcesFree(bool timed)
{
	const uint32_t mask = turnBit | (timed ? launchBit : 0);
	if ((NRF_PPI->CHEN & mask) || NRF_PPI->CHG[group])
		return false;
	for (unsigned i = 0; i < 6; ++i)
		if (NRF_PPI->CHG[i] & mask)
			return false;
	for (unsigned i = turn; i <= (timed ? launch : turn); ++i)
		if (NRF_PPI->CH[i].EEP || NRF_PPI->CH[i].TEP ||
		    NRF_PPI->FORK[i].TEP)
			return false;
	return true;
}

bool startClock()
{
	if (clockStarted)
		return true;
	if (NRF_TIMER1->INTENSET || NRF_TIMER1->SHORTS || NRF_TIMER1->MODE ||
	    NRF_TIMER1->PRESCALER || NRF_TIMER1->BITMODE)
		return false;
	NRF_TIMER1->BITMODE = TIMER_BITMODE_BITMODE_32Bit;
	NRF_TIMER1->PRESCALER = 4;
	NRF_TIMER1->TASKS_CLEAR = 1;
	NRF_TIMER1->TASKS_START = 1;
	clockStarted = true;
	return true;
}

void release(bool timed)
{
	NRF_PPI->CHENCLR = turnBit | (timed ? launchBit : 0);
	__DSB();
	NRF_PPI->CHG[group] = 0;
	for (unsigned i = turn; i <= (timed ? launch : turn); ++i) {
		NRF_PPI->CH[i].EEP = 0;
		NRF_PPI->CH[i].TEP = 0;
		NRF_PPI->FORK[i].TEP = 0;
	}
	NRF_RADIO->SHORTS = 0;
	if (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled) {
		NRF_RADIO->EVENTS_DISABLED = 0;
		NRF_RADIO->TASKS_DISABLE = 1;
		const uint32_t stop = micros();
		while (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled &&
		       (uint32_t)(micros() - stop) < 250u) {
		}
		if (NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled)
			health.fallback = true;
	}
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->EVENTS_END = 0;
	NRF_RADIO->PACKETPTR = (uint32_t)rfrx;
}
}

void pollEngineReset()
{
	health = PollHealth();
	plan.valid = false;
	active = POLL_CONTROL;
}

uint8_t pollEngineStatus()
{
	return health.status(pollMode(cfgExtRead(CFG_EXT_ENGINE)));
}

PollMode pollEngineSelect(bool eligible)
{
	const PollMode selected = pollMode(cfgExtRead(CFG_EXT_ENGINE));
	active = eligible && health.available() ? selected : POLL_CONTROL;
	if (active == POLL_TIMED && !startClock()) {
		health.fallback = true;
		active = POLL_CONTROL;
	}
	if (active != POLL_TIMED)
		plan.valid = false;
	if (!eligible)
		health.missed = 0;
	return active;
}

bool pollEngineDue(uint32_t elapsedUs)
{
	if (active != POLL_TIMED || !plan.valid)
		return elapsedUs >= g_pollUs;
	// If the hardware clock stalls, the independent loop clock
	// must still allow ordinary polls to resume.
	if (elapsedUs > 2u * PollPlan::period)
		plan.valid = false;
	return plan.ready(ticks());
}

bool pollEngineRoom(uint32_t budgetUs)
{
	return !health.fallback && plan.room(ticks(), budgetUs);
}

bool pollEngineFinish(uint8_t slot, bool replied)
{
	return health.finish(slot, replied);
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
	NRF_RADIO->PACKETPTR = (uint32_t)rfrx;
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
	NRF_PPI->CH[turn].EEP = (uint32_t)&NRF_RADIO->EVENTS_DISABLED;
	NRF_PPI->CH[turn].TEP = (uint32_t)&NRF_RADIO->TASKS_RXEN;
	NRF_PPI->FORK[turn].TEP = (uint32_t)&NRF_PPI->TASKS_CHG[group].DIS;
	__DMB();
	NRF_PPI->CHENSET = turnBit;
	const uint32_t armed = micros();
	if (timed) {
		NRF_PPI->CH[launch].EEP =
			(uint32_t)&NRF_TIMER1->EVENTS_COMPARE[0];
		NRF_PPI->CH[launch].TEP = (uint32_t)&NRF_RADIO->TASKS_TXEN;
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
	       (uint32_t)(micros() - armed) < 900u) {
	}
	if (!NRF_RADIO->EVENTS_DISABLED || (NRF_PPI->CHEN & turnBit)) {
		release(timed);
		health.fallback = true;
		return POLL_MISS;
	}
	// END and DISABLED are shared with TX. Only RX asserts a CRC event.
	const uint32_t listening = micros();
	while (!NRF_RADIO->EVENTS_CRCOK && !NRF_RADIO->EVENTS_CRCERROR &&
	       (uint32_t)(micros() - listening) < window) {
	}
	release(timed);
	__DMB();
	if (NRF_RADIO->EVENTS_CRCOK)
		return POLL_RECEIVED;
	return NRF_RADIO->EVENTS_CRCERROR ? POLL_BAD_CRC : POLL_MISS;
}
