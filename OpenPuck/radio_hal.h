// The owner holds the DMA buffer until the foreground consumes this
// one-entry mailbox. No IRQ code calls USB, the RTOS or a decoder.
#pragma once
namespace transport
{
constexpr uint32_t gateBit = 1u << 13;
struct Mailbox {
	volatile bool complete = false;
	volatile uint32_t end = 0;
	volatile uint8_t crc = 0;
	volatile bool txOnly = false, survey = false;
	volatile bool gated = false;
	bool earlyTimeout() const
	{
		// An addressed packet can finish after CC3. Its ADDRESS has
		// already removed the early cutoff from the enabled mask.
		return gated && NRF_TIMER1->EVENTS_COMPARE[3] &&
		       (NRF_PPI->CHEN & gateBit);
	}
	bool available() const
	{
		return !NRF_RADIO->INTENSET && !NVIC_GetEnableIRQ(RADIO_IRQn);
	}
	void open(bool tx, bool scan, bool gate = false)
	{
		complete = false;
		crc = 0;
		txOnly = tx;
		survey = scan;
		gated = gate;
		NVIC_ClearPendingIRQ(RADIO_IRQn);
		NVIC_SetPriority(RADIO_IRQn, 5);
		NRF_RADIO->INTENSET = RADIO_INTENSET_DISABLED_Msk;
		NVIC_EnableIRQ(RADIO_IRQn);
	}
	void close()
	{
		NRF_RADIO->INTENCLR = RADIO_INTENSET_DISABLED_Msk;
		NVIC_DisableIRQ(RADIO_IRQn);
		__DSB();
		NVIC_ClearPendingIRQ(RADIO_IRQn);
	}
	void capture()
	{
		if (!NRF_RADIO->EVENTS_DISABLED)
			return;
		NRF_RADIO->EVENTS_DISABLED = 0;
		__DSB();
		// The first DISABLED also launches RX through PPI. A delayed IRQ
		// can cover both transitions, so judge completion by RX evidence.
		if (complete || NRF_RADIO->STATE != RADIO_STATE_STATE_Disabled)
			return;
		const bool good = NRF_RADIO->EVENTS_CRCOK,
			   bad = NRF_RADIO->EVENTS_CRCERROR;
		if (!txOnly && !survey && !good && !bad &&
		    !NRF_TIMER1->EVENTS_COMPARE[2] && !earlyTimeout())
			return;
		end = NRF_TIMER1->CC[3];
		crc = good ? 2 : bad ? 1 : 0;
		__DMB();
		complete = true;
	}
};
static Mailbox mailbox;
}
extern "C" void RADIO_IRQHandler()
{
	transport::mailbox.capture();
}
