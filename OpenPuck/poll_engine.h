#pragma once
#include "poll_plan.h"
#include "link3.h"

// B/C require one bond. D searches all stored Switch Pro slots.
// Link3 holds the radio across loop iterations until pollAsyncRead completes.
PollMode pollEngineSelect(bool eligible, bool switchPro);
bool pollEngineDue(uint32_t elapsedUs);
bool pollEngineRoom(uint32_t budgetUs);
bool pollEngineFinish(uint8_t slot, bool replied);
void pollEngineControl(uint8_t slot, bool fresh);
uint8_t pollEngineStatus();
void pollEngineReset();

enum PollReply : uint8_t { POLL_MISS, POLL_BAD_CRC, POLL_RECEIVED };
PollReply pollEngineExchange(uint8_t s1, uint32_t window, bool retry);

struct Link3Result {
	PollReply reply;
	uint32_t receivedUs, launchUs, slipUs;
	bool fault;
};
bool pollAsyncArm(const Link3Cycle &cycle, const uint8_t *data, uint8_t len);
bool pollAsyncRead(Link3Result &result);
bool pollAsyncSelected();
uint32_t pollAsyncClock();
bool pollSurveyClock();
