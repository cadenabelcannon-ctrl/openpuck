// Host register model for the actual poll engine. See tests/link3.sh.
// Inject each peripheral event explicitly. No assumption about RF quality.
#include "poll_engine.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

static uint32_t us, ms, channels, dwtOffset;
static bool stepping, coarse;
static PollMode selection = POLL_ASYNC;
static void advance();
static uint32_t micros()
{
	advance();
	if (coarse)
		return ((uint64_t)us * 1024 / 1000000) * 1000000 / 1024;
	return (us + dwtOffset) & 0x03ffffffu;
}
static uint32_t millis()
{
	advance();
	return ms;
}
static uint32_t g_pollUs = 4000;
static uint8_t cfgExtRead(int)
{
	return selection;
}
static const int CFG_EXT_ENGINE = 4;
static const int TIMER_BITMODE_BITMODE_32Bit = 3,
		 RADIO_STATE_STATE_Disabled = 0;
static const unsigned RADIO_SHORTS_READY_START_Msk = 1,
		      RADIO_SHORTS_END_DISABLE_Msk = 2,
		      RADIO_SHORTS_ADDRESS_RSSISTART_Msk = 4,
		      RADIO_SHORTS_DISABLED_RSSISTOP_Msk = 8;
static uint8_t rfrx[100], g_sessBase[4][4], g_sessPrefix[4];
static int primask;
static uint32_t __get_PRIMASK()
{
	return primask;
}
static void __disable_irq()
{
	primask = 1;
}
static void __set_PRIMASK(uint32_t m)
{
	primask = m;
}
static void __DMB()
{
}
static void __DSB()
{
}

struct PpiModel {
	struct Entry {
		uintptr_t EEP, TEP;
	} CH[20], FORK[20];
	struct Group {
		uint32_t DIS;
	} TASKS_CHG[6];
	uint32_t CHG[6];
	struct Read {
		operator uint32_t() const
		{
			return channels;
		}
	} CHEN;
	struct Set {
		void operator=(uint32_t mask)
		{
			channels |= mask;
		}
	} CHENSET;
	struct Clear {
		void operator=(uint32_t mask)
		{
			channels &= ~mask;
		}
	} CHENCLR;
};
static PpiModel ppi;
static auto NRF_PPI = &ppi;
struct TimerModel {
	uint32_t INTENSET, SHORTS, MODE, PRESCALER, BITMODE, TASKS_CLEAR,
		TASKS_START;
	uint32_t CC[4], EVENTS_COMPARE[4];
	struct Capture {
		uint32_t value;
		uint32_t *operator&()
		{
			return &value;
		}
		void operator=(uint32_t v)
		{
			value = v;
			advance();
		}
	} TASKS_CAPTURE[4];
};
static TimerModel timer;
static auto NRF_TIMER1 = &timer;
struct RadioModel {
	uint32_t STATE, EVENTS_DISABLED, EVENTS_END, EVENTS_CRCOK,
		EVENTS_CRCERROR;
	uint32_t TASKS_TXEN, TASKS_RXEN, TASKS_DISABLE, SHORTS;
	uintptr_t PACKETPTR;
};
static RadioModel radio;
static auto NRF_RADIO = &radio;
static void rfConfigIdle(uint8_t ch)
{
	assert(ch == 52);
	radio.PACKETPTR = (uintptr_t)rfrx;
}
static int expectedSlot = 2;
static void rfSetAddr(const uint8_t *addr, uint8_t)
{
	assert(addr == g_sessBase[expectedSlot]);
}

#include "poll_engine.cpp"

static void at(uint32_t t)
{
	us = t;
	timer.CC[1] = t;
}

static void event(uint32_t &e)
{
	e = 1;
	unsigned enabled = channels;
	for (unsigned i = 0; i < 20; i++) {
		if (!(enabled & (1u << i)) || ppi.CH[i].EEP != (uintptr_t)&e)
			continue;
		const uintptr_t task = ppi.CH[i].TEP;
		if (task == (uintptr_t)&radio.TASKS_TXEN)
			radio.STATE = 1;
		else if (task == (uintptr_t)&radio.TASKS_RXEN)
			radio.STATE = 2;
		else if (task == (uintptr_t)&radio.TASKS_DISABLE)
			radio.STATE = 0;
		else if (task == (uintptr_t)&timer.TASKS_CAPTURE[3])
			timer.CC[3] = us;
		else
			assert(false);
		if (ppi.FORK[i].TEP == (uintptr_t)&ppi.TASKS_CHG[5].DIS)
			channels &= ~ppi.CHG[5];
	}
}

static void end()
{
	assert((radio.SHORTS & 3) == 3);
	event(radio.EVENTS_END);
	radio.STATE = 0;
	event(radio.EVENTS_DISABLED);
}

static void clean()
{
	assert(!primask && !radio.SHORTS && !ppi.CHG[5] && !channels);
	for (int i = 8; i < 12; i++)
		assert(!ppi.CH[i].EEP && !ppi.CH[i].TEP && !ppi.FORK[i].TEP);
}

// B/C wait inside the driver. Advance the peripherals on clock reads
// so a boundary can occur between arming TX and seeing its DISABLED.
static uint32_t startUs, txUs;
static bool silent, stopped, sent;
static void advance()
{
	if (!stepping)
		return;
	++us;
	assert(us - startUs < 12000);
	ms = (us - startUs) / 1000u;
	if (!stopped) {
		timer.CC[1] = us;
		if ((channels & (1u << 9)) && timer.CC[0] == us)
			event(timer.EVENTS_COMPARE[0]);
	}
	if (radio.TASKS_DISABLE) {
		radio.TASKS_DISABLE = 0;
		radio.STATE = 0;
	}
	if (radio.TASKS_TXEN) {
		radio.TASKS_TXEN = 0;
		radio.STATE = 1;
	}
	if (radio.STATE == 1 && !sent) {
		sent = true;
		txUs = us;
	}
	if (radio.STATE == 1 && us - txUs == 92)
		end();
	if (radio.STATE == 2 && !silent && us - txUs == 382) {
		radio.EVENTS_CRCOK = 1;
		end();
	}
}

static PollReply replay(PollMode mode, uint32_t when, bool retry = false)
{
	selection = mode;
	pollEngineReset();
	at(when);
	ms = 0;
	startUs = us;
	sent = false;
	assert(pollEngineSelect(true, true) == mode);
	stepping = true;
	PollReply reply = pollEngineExchange(1, 1200, retry);
	stepping = false;
	clean();
	return reply;
}

static void synchronous()
{
	unsigned failures = 0;
	for (auto mode : { POLL_TURN, POLL_TIMED }) {
		for (unsigned which = 0; which < 3; ++which) {
			coarse = which == 0;
			// Isolate the hardware wrap from the DWT wrap.
			dwtOffset = which == 2 ? 10000u : 0u;
			// First RTOS tick, DWT wrap and TIMER1 wrap.
			uint32_t boundary = coarse     ? 977 :
					    which == 1 ? 1u << 26 :
							 0u;
			unsigned misses = 0, latches = 0;
			for (uint32_t before = 1; before <= 512; ++before) {
				if (replay(mode, boundary - before) !=
				    POLL_RECEIVED)
					++misses;
				if (pollEngineStatus() & 8u)
					++latches;
			}
			printf("%c %s: %u missed, %u latched / 512 boundary cases\n",
			       mode == POLL_TURN ? 'B' : 'C',
			       coarse	  ? "RTOS" :
			       which == 1 ? "DWT" :
					    "TIMER1",
			       misses, latches);
			failures += misses + latches;
		}
	}
	dwtOffset = 0;
	assert(!failures);
	assert(timer.TASKS_START && timer.PRESCALER == 4);
	// A DWT wrap between two polls must not advance the 4 ms beat.
	assert(replay(POLL_TIMED, (1u << 26) - 500) == POLL_RECEIVED);
	const uint32_t target = txUs + PollPlan::period;
	at(target - 301);
	ms = 3;
	assert(!pollEngineDue(0xfc000000u));
	at(target - 300);
	assert(pollEngineDue(0xfc000000u));
	startUs = us;
	sent = false;
	stepping = true;
	assert(pollEngineExchange(3, 1200, false) == POLL_RECEIVED);
	stepping = false;
	assert(txUs == target);
	clean();
	for (auto mode : { POLL_TURN, POLL_TIMED }) {
		coarse = true;
		assert(replay(mode, 940, true) == POLL_RECEIVED);
		silent = true;
		assert(replay(mode, 940) == POLL_MISS);
		assert(!(pollEngineStatus() & 8u));
		assert(us - txUs >= 1292 && us - txUs < 1350);
		stopped = true;
		assert(replay(mode, 940) == POLL_MISS);
		assert(pollEngineSelect(true, true) == POLL_CONTROL);
		stopped = silent = false;
	}
	// Mode B also needs exclusive access to TIMER1 before use.
	clockStarted = false;
	timer = {};
	timer.PRESCALER = 4;
	timer.INTENSET = 1;
	selection = POLL_TURN;
	pollEngineReset();
	assert(pollEngineSelect(true, true) == POLL_CONTROL);
	assert(!timer.TASKS_START && timer.INTENSET == 1);
	timer.INTENSET = 0;
	timer.PRESCALER = 3;
	pollEngineReset();
	assert(pollEngineSelect(true, true) == POLL_CONTROL);
	assert(!timer.TASKS_START && timer.PRESCALER == 3);
	timer.PRESCALER = 4;
	pollEngineReset();
	assert(pollEngineSelect(true, true) == POLL_TURN && timer.TASKS_START);
	selection = POLL_ASYNC;
	coarse = false;
	ms = 0;
	pollEngineReset();
}

#include "link3_session.h"

int main()
{
	setbuf(stdout, nullptr);
	timer.PRESCALER = 4;
	synchronous();
	// D must acquire TIMER1 from cold boot without B or C priming it.
	clockStarted = false;
	timer = {};
	timer.PRESCALER = 4;
	Link3Result r;
	Link3Cycle c;
	const uint8_t e3 = 0xe3;
	at(0xffffffc0);
	assert(pollEngineSelect(false, true) == POLL_ASYNC);
	assert(pollEngineSelect(true, true) == POLL_ASYNC);
	uint32_t expected = us + 24;
	for (unsigned i = 0; i < 40000; i++) {
		c.begin(2, 52, i, i, i);
		ms += 4;
		assert(pollEngineDue(4000));
		assert(pollAsyncArm(c, &e3, 1));
		assert(!primask && timer.CC[0] == expected &&
		       timer.CC[2] == expected + 1316);
		assert(radio.PACKETPTR == (uintptr_t)rfrx);
		assert(rfrx[0] == 1 && rfrx[1] == pollS1(i) && rfrx[2] == e3);
		assert(!pollAsyncRead(r));
		at(expected);
		event(timer.EVENTS_COMPARE[0]);
		assert(radio.STATE == 1 && !pollAsyncRead(r));
		at(expected + 92);
		end();
		assert(radio.STATE == 2 && !pollAsyncRead(r));
		if (i % 4 == 0) {
			at(timer.CC[2]);
			event(timer.EVENTS_COMPARE[2]);
			event(radio.EVENTS_DISABLED);
			assert(radio.STATE == 0 && pollAsyncRead(r));
			assert(r.reply == POLL_MISS && !r.fault);
		} else {
			at(expected + 382);
			if (i % 4 == 1)
				radio.EVENTS_CRCERROR = 1;
			else
				radio.EVENTS_CRCOK = 1;
			end();
			assert(radio.STATE == 0);
			at(expected + 900);
			assert(pollAsyncRead(r) && !r.fault);
			assert(r.receivedUs == expected + 382 && !r.slipUs);
			assert(r.reply ==
			       (i % 4 == 1 ? POLL_BAD_CRC : POLL_RECEIVED));
		}
		assert(!pollAsyncRead(r));
		clean();
		at(expected + 1800);
		expected += 4000;
	}
	// A retry keeps its poll ID. A following relay uses a separate
	// ID and shorter receive window. Neither moves the next poll.
	const uint8_t payload[] = { 0xea, 4, 5, 6, 7 };
	assert(c.retry(false, true, true));
	for (int relay = 0; relay < 2; ++relay) {
		const uint32_t launchAt = us + PollPlan::guard;
		if (relay)
			c.stage = Link3Stage::Relay;
		assert(pollAsyncArm(c, relay ? payload : &e3,
				    relay ? sizeof(payload) : 1));
		assert(timer.CC[0] == launchAt);
		assert(timer.CC[2] == launchAt + (relay ? 532 : 1316));
		assert(rfrx[1] == (relay ? relayS1(c.pid) : pollS1(c.pid)));
		if (relay)
			assert(!memcmp(rfrx + 2, payload, sizeof(payload)));
		at(launchAt);
		event(timer.EVENTS_COMPARE[0]);
		at(launchAt + 92);
		end();
		at(launchAt + 380);
		radio.EVENTS_CRCOK = 1;
		end();
		assert(pollAsyncRead(r) && !r.fault &&
		       r.reply == POLL_RECEIVED);
		clean();
	}
	c.begin(2, 52, 0, 0, 0);
	// Lost launch and an independent clock failure must release PPI.
	assert(pollAsyncArm(c, &e3, 1));
	assert(timer.CC[0] == expected);
	ms += 7;
	assert(pollAsyncRead(r) && r.fault);
	clean();
	assert(pollEngineSelect(true, true) == POLL_ASYNC);
	assert((pollEngineStatus() & 8) && !pollEngineDue(40000));
	ms += 32;
	assert(pollEngineDue(40000));
	channels = 1u << 10;
	assert(!pollAsyncArm(c, &e3, 1));
	assert(channels == (1u << 10) && !radio.SHORTS);
	assert(pollEngineSelect(true, true) == POLL_ASYNC);
	ms += 63;
	assert(!pollEngineDue(40000));
	channels = 0;
	++ms;
	assert(pollEngineDue(40000));
	assert(pollAsyncArm(c, &e3, 1));
	at(timer.CC[0]);
	event(timer.EVENTS_COMPARE[0]);
	at(us + 92);
	end();
	at(us + 290);
	radio.EVENTS_CRCOK = 1;
	end();
	assert(pollAsyncRead(r) && !r.fault && r.reply == POLL_RECEIVED);
	assert(!(pollEngineStatus() & 8));
	clean();
	testSwitchSession();
	puts("Link3 register replay passed");
}
