#include "stream_output.h"
#include "link_stats.h"
#include "mode_switch_pro.h"
#include "poll_engine.h"
#include "triton.h"
#include <Arduino.h>

namespace
{
struct Input {
	Link3Buttons changes;
	uint32_t received = 0;
	bool pending = false;
};
struct Endpoint {
	Link3Pacer pace;
	uint32_t lastMs = 0;
};
static Input samples[NSLOT];
static Endpoint endpoints[NSLOT];

// Switch Pro captures mapped bits (including thresholded triggers) as
// before. The other builders translate raw button bits at emit time.
// Axes, motion samples and timestamps always use the latest input.
uint32_t currentButtons(uint8_t bond)
{
	return g_usbMode == MODE_SW_PRO ? switchProButtons(bond) :
					  g_in[bond].buttons;
}
}

void streamReset()
{
	for (unsigned i = 0; i < NSLOT; ++i) {
		streamClear(i);
		endpoints[i] = Endpoint();
	}
}

void streamClear(uint8_t bond)
{
	if (bond < NSLOT) {
		samples[bond].changes.reset();
		samples[bond].pending = false;
	}
}

void streamCapture(uint8_t bond, uint32_t receivedUs)
{
	if (bond >= NSLOT || !streamMode(g_usbMode))
		return;
	auto &sample = samples[bond];
	if (sample.changes.push(currentButtons(bond), receivedUs))
		link3Overflow(bond);
	sample.received = receivedUs;
	sample.pending = true;
}

bool streamDue(uint8_t port)
{
	if (port >= NSLOT)
		return false;
	auto &ep = endpoints[port];
	const uint32_t now = millis();
	if (pollAsyncSelected()) {
		if (!ep.pace.due(pollAsyncClock()))
			return false;
	} else {
		ep.pace.valid = false;
		if (now - ep.lastMs < USB_STREAM_MS)
			return false;
	}
	ep.lastMs = now;
	return true;
}

uint32_t streamButtons(uint8_t bond)
{
	if (bond >= NSLOT)
		return 0;
	const auto current = currentButtons(bond);
	if (!pollAsyncSelected()) {
		streamClear(bond);
		return current;
	}
	return samples[bond].changes.pop(current, pollAsyncClock());
}

void streamQueued(uint8_t bond)
{
	if (bond >= NSLOT)
		return;
	linkStatsUsbQueued(bond, millis());
	auto &sample = samples[bond];
	if (sample.pending && pollAsyncSelected()) {
		const uint32_t queueUs = pollAsyncClock();
		const uint32_t age = queueUs - sample.received;
		transport::stats().slot[bond].queued(age, queueUs);
		link3Queued(bond, age);
	}
	sample.pending = false;
}
