// Host register model for the actual poll engine. See tests/link3.sh.
// Inject each peripheral event explicitly. No assumption about RF quality.
#include "poll_engine.h"
#include <cassert>
#include <cstdlib>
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
static uint8_t rfrx[132], g_sessBase[4][4], g_sessPrefix[4];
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
		uint32_t DIS, EN;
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
static bool irqEnabled, delayIrq;
static int RADIO_IRQn;
static const uint32_t RADIO_INTENSET_DISABLED_Msk = 16;
static void NVIC_ClearPendingIRQ(int)
{
}
static void NVIC_SetPriority(int, int)
{
}
static void NVIC_EnableIRQ(int)
{
	irqEnabled = true;
}
static void NVIC_DisableIRQ(int)
{
	irqEnabled = false;
}
static bool NVIC_GetEnableIRQ(int)
{
	return irqEnabled;
}
static uint8_t g_rfBase[4], g_rfPrefix;
struct RadioModel {
	uint32_t EVENTS_READY, EVENTS_RSSIEND, TASKS_RSSISTART, TASKS_RSSISTOP,
		INTENSET, RSSISAMPLE;
	struct Clear {
		void operator=(uint32_t);
	} INTENCLR;
	uint32_t STATE, EVENTS_ADDRESS, EVENTS_DISABLED, EVENTS_END,
		EVENTS_CRCOK, EVENTS_CRCERROR;
	uint32_t TASKS_TXEN, TASKS_RXEN, TASKS_DISABLE, SHORTS;
	uint32_t PCNF0, PCNF1;
	uintptr_t PACKETPTR;
};
static RadioModel radio;
static auto NRF_RADIO = &radio;
void RadioModel::Clear::operator=(uint32_t v)
{
	radio.INTENSET &= ~v;
}
static uint8_t tuned;
static void rfConfigIdle(uint8_t ch)
{
	tuned = ch;
	assert(ch == 52 || ch == 2 || ch == 80 || ch == 8);
	radio.PCNF1 = 0x1040060;
	radio.PCNF0 = 0x30008;
	radio.PACKETPTR = (uintptr_t)rfrx;
}
static int modelPeer = -1;
static int expectedSlot = 2;
static void rfSetAddr(const uint8_t *addr, uint8_t)
{
	assert(addr == g_rfBase || addr == g_sessBase[expectedSlot] ||
	       (modelPeer >= 0 && addr == g_sessBase[modelPeer]));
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
		else if (task == (uintptr_t)&radio.TASKS_RSSISTART)
			radio.EVENTS_RSSIEND = 1;
		else if (task == (uintptr_t)&ppi.TASKS_CHG[4].EN)
			channels |= ppi.CHG[4];
		else if (task == (uintptr_t)&ppi.TASKS_CHG[3].DIS)
			channels &= ~ppi.CHG[3];
		else if (task == (uintptr_t)&timer.TASKS_CAPTURE[3])
			timer.CC[3] = us;
		else
			assert(false);
		if (ppi.FORK[i].TEP == (uintptr_t)&timer.TASKS_CAPTURE[0])
			timer.CC[0] = us;
		if (ppi.FORK[i].TEP == (uintptr_t)&ppi.TASKS_CHG[5].DIS)
			channels &= ~ppi.CHG[5];
	}
	if (&e == &radio.EVENTS_DISABLED && irqEnabled && !delayIrq)
		RADIO_IRQHandler();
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
	assert(radio.PCNF1 == 0x1040060);
	assert(!primask && !radio.SHORTS && !ppi.CHG[5] && !ppi.CHG[4] &&
	       !ppi.CHG[3] && !channels);
	for (int i = 8; i < 15; i++)
		assert(!ppi.CH[i].EEP && !ppi.CH[i].TEP && !ppi.FORK[i].TEP);
}

// The simulated CPU continues to advance during peripheral cleanup.
static void advance()
{
	if (!stepping)
		return;
	++us;
	timer.CC[1] = us;
	if (us % 1000 == 0)
		++ms;
	if (radio.TASKS_DISABLE) {
		radio.TASKS_DISABLE = 0;
		radio.STATE = 0;
		event(radio.EVENTS_DISABLED);
	}
}
#include "link3_session.h"
#include "link6_replay.h"

static void addressTests()
{
	PollCycle c;
	ExchangeResult r;
	uint8_t data[13] = { 0xe3 };
	for (unsigned i = 0; i < 10; ++i) {
		pollEngineReset();
		pollEngineSelect(true, true);
		c.begin(2, 52, i, 0, 0);
		c.measureAddress = true;
		c.gateAddress = i != 5;
		const uint8_t len = i == 6 ? 13 : 1;
		if (i == 7)
			ppi.CH[12].EEP = 42;
		if (i == 8)
			ppi.CHG[3] = 1u << 18;
		if (i == 9)
			channels = 1u << 14;
		at(0xffffff60u);
		assert(pollAsyncArm(c, data, len));
		const uint32_t t = timer.CC[0], edge = t + 312 + 4 * len;
		at(t);
		event(timer.EVENTS_COMPARE[0]);
		at(t + 64);
		event(radio.EVENTS_ADDRESS);
		at(t + 92 + 4 * (len - 1));
		end();
		assert(radio.STATE == 2 && timer.CC[0] == t &&
		       !pollAsyncRead(r));
		if (i < 7)
			assert(timer.CC[3] == edge && !(channels & launchBit));
		if (i == 0 || i == 1) {
			assert(channels & transport::gateBit);
			at(edge);
			event(timer.EVENTS_COMPARE[3]);
			assert(!radio.STATE);
			delayIrq = i == 1;
			event(radio.EVENTS_DISABLED);
			if (delayIrq) {
				at(edge + 1000);
				event(timer.EVENTS_COMPARE[2]);
				delayIrq = false;
				RADIO_IRQHandler();
			}
			assert(pollAsyncRead(r) && r.early && r.gated &&
			       r.receivedUs == edge && r.reply == POLL_MISS &&
			       !r.fault);
		} else {
			const uint32_t address = i == 5 ? 420 : 220;
			if (i != 5) {
				at(t + address);
				event(radio.EVENTS_ADDRESS);
			}
			if (i < 7) {
				at(edge);
				event(timer.EVENTS_COMPARE[3]);
			}
			assert(radio.STATE == 2 && !pollAsyncRead(r));
			if (i == 5) {
				at(t + address);
				event(radio.EVENTS_ADDRESS);
			}
			if (i == 4) {
				at(timer.CC[2]);
				event(timer.EVENTS_COMPARE[2]);
				event(radio.EVENTS_DISABLED);
				assert(pollAsyncRead(r) && !r.early &&
				       r.reply == POLL_MISS && !r.fault);
			} else {
				at(t + 650);
				if (i == 3) {
					radio.EVENTS_RSSIEND = 1;
					radio.RSSISAMPLE = 81;
					radio.EVENTS_CRCERROR = 1;
				} else
					radio.EVENTS_CRCOK = 1;
				end();
				assert(pollAsyncRead(r) && !r.early &&
				       !r.fault && r.receivedUs == t + 650);
				assert(r.rssi == (i == 3 ? 81 : 0));
				assert(r.measured == (i < 7) &&
				       r.gated == (i < 7 && i != 5));
				assert(r.addressUs == (i < 7 ? address : 0));
				assert(r.reply ==
				       (i == 3 ? POLL_BAD_CRC : POLL_RECEIVED));
			}
		}
		if (i == 7) {
			assert(ppi.CH[12].EEP == 42);
			ppi.CH[12].EEP = 0;
		}
		if (i == 8) {
			assert(ppi.CHG[3] == (1u << 18));
			ppi.CHG[3] = 0;
		}
		if (i == 9) {
			assert(channels == (1u << 14));
			channels = 0;
		}
		clean();
	}
	pollEngineReset();
	at(50000);
	puts("RX address, wide controls, truncated reply, rollover and PPI conflicts passed");
}

int main(int argc, char **argv)
{
	setbuf(stdout, nullptr);
	timer.PRESCALER = 4;
	assert(pollMode(1) == POLL_ASYNC && pollMode(2) == POLL_ASYNC);
	timer.INTENSET = 1;
	assert(!pollSurveyClock());
	timer.INTENSET = 0;
	timer.PRESCALER = 3;
	assert(!pollSurveyClock());
	// D must acquire TIMER1 from cold boot without B or C priming it.
	clockStarted = false;
	timer = {};
	timer.PRESCALER = 4;
	ExchangeResult r;
	PollCycle c;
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
		assert(radio.PCNF1 == 0x1040080);
		assert(radio.PCNF0 == 0x01030008);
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
			c.stage = ExchangeStage::Relay;
		assert(pollAsyncArm(c, relay ? payload : &e3,
				    relay ? sizeof(payload) : 1));
		assert(timer.CC[0] == launchAt);
		assert(timer.CC[2] == launchAt + (relay ? 882 : 1316));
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
	addressTests();
	if (argc > 2) {
		g_usbMode = atoi(argv[2]);
		assert(modeValid(g_usbMode));
	}
	testModeSession(argc > 1);
	testPeers();
	testAuxiliary();
	testPolicy6();
	puts("Link6 register replay passed");
	return 0;
}
