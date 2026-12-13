#pragma once
#include "poll_plan.h"

// Only the steady-state, single-bond Switch Pro path can own the engine.
// Every exchange releases the radio and PPI before returning to loop().
PollMode pollEngineSelect(bool eligible);
bool pollEngineDue(uint32_t elapsedUs);
bool pollEngineRoom(uint32_t budgetUs);
bool pollEngineFinish(uint8_t slot, bool replied);
void pollEngineControl(uint8_t slot, bool fresh);
uint8_t pollEngineStatus();
void pollEngineReset();

enum PollReply : uint8_t { POLL_MISS, POLL_BAD_CRC, POLL_RECEIVED };
PollReply pollEngineExchange(uint8_t s1, uint32_t window, bool retry);
