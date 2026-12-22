#pragma once
#include "poll_plan.h"
#include "poll_cycle.h"

// D shares the same radio across every USB personality.
// Link6 holds the radio across loop iterations until pollAsyncRead completes.
PollMode pollEngineSelect(bool eligible, bool supported);
bool pollEngineDue(uint32_t elapsedUs);
bool pollEngineRoom(uint32_t budgetUs);
bool pollEngineFinish(uint8_t slot, bool replied);
uint8_t pollEngineStatus();
void pollEngineReset();

enum PollReply : uint8_t { POLL_MISS, POLL_BAD_CRC, POLL_RECEIVED };

struct ExchangeResult {
	PollReply reply;
	uint32_t receivedUs, launchUs, slipUs;
	bool fault;
	bool measured, gated, early;
	uint32_t addressUs;
	uint8_t rssi;
};
bool pollAsyncArm(const PollCycle &cycle, const uint8_t *data, uint8_t len);
bool pollAsyncRead(ExchangeResult &result);
bool pollAsyncSelected();
uint32_t pollLaunchEstimate();
uint32_t pollAsyncClock();
bool pollSurveyClock();
