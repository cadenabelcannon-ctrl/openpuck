// A fresh input report advances the controller sequence. Radio delivery
// includes repeated reports. Track both to distinguish loss and stale input.
//
// Per-controller totals since reset and a rolling minute use connected
// time so sessions of different lengths can be compared. Gaps at least
// 2.5 s include reconnects and stay out of stutter rates. The separate
// trace includes them. All writers run in loop context. Only an explicit
// Switch shutdown queues a flash save, never a momentary outage.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "poll_plan.h"
#include "channel_policy.h"
#include "radio_scheduler.h"

#define LS_STUTTER_MS 40u
#define LS_FREEZE_MS 100u
#define LS_GAP_MAX_MS 2500u
#define LS_WINDOW_S 60u
#define LS_LOG_MAX 8u

#define LS_CAUSE_HITCH 1 // the channel manager requested the move
#define LS_CAUSE_OTHER \
	2 // the 0.9.67 recovery, a manual hop, or the journal builder

// Only missed-reply gaps are evidence for changing frequency.
bool linkStatsPoll(uint8_t slot, bool replied, bool fresh, uint32_t now,
		   uint8_t channel = 0, PollMode mode = POLL_CONTROL,
		   bool recovery = false);
void linkStatsUsbQueued(uint8_t slot, uint32_t now);
void linkStatsHandoff(uint8_t mask);

#define LS_SNAPSHOT_LEN 22u
#define LS_TRACE_V1_LEN (8u + 8u * 10u)
#define LS_TRACE_V2_LEN (LS_TRACE_V1_LEN + 4u * 4u)
#define LS_TRACE_V3_LEN (LS_TRACE_V2_LEN + 8u * 4u)
#define LS_TRACE_LEN (LS_TRACE_V3_LEN + 96u)
static_assert(LS_TRACE_LEN + 2u <= 256u, "USB vendor FIFO");
void link4Attempt(uint8_t slot, uint8_t ch, bool timeout, bool crc, bool retry,
		  bool fresh, uint32_t now, uint8_t rssi = 0);
void link3Fault(uint8_t slot);
void link3Launch(uint8_t slot, uint32_t slip);
void link3Queued(uint8_t slot, uint32_t age);
void link3Overflow(uint8_t slot);
#define LS_V6_LEN (LS_SNAPSHOT_LEN + LS_TRACE_LEN)
#define LS_V7_LEN (LS_V6_LEN + spectrum::reportSize)
#define LS_RECORD_LEN (LS_V7_LEN + transport::recordSize)
extern uint8_t g_lastSession[LS_RECORD_LEN];
void linkStatsTrace(uint8_t *out, uint8_t slot);
void linkStatsSnapshot(uint8_t *out, uint8_t slot, uint8_t channel,
		       bool adaptive);
// Closes finished seconds; call at least once a second.
void linkStatsTick(uint32_t now);
// Zero every counter and the move log (the panel's Reset button).
void linkStatsReset(uint32_t now);
// A channel move finished. ok = landed on `to` (false = rolled back / aborted).
void linkStatsLogMove(uint8_t from, uint8_t to, uint8_t cause, bool ok,
		      uint32_t now);
// Stutters across all controllers in the last LS_WINDOW_S seconds.
uint16_t linkStatsRecentStutters();

// Policy state shown alongside the counters.
struct LinkStatsPolicy {
	uint8_t channel; // current session channel
	uint8_t flags; // LSP_*
	uint8_t futile; // hitch policy's futile-move streak
	uint8_t recentHitches; // hitch policy's last-20 s count
	uint8_t engine;
};
#define LSP_JUDGING \
	0x01 // the hitch policy is watching the link (exactly one controller connected)
#define LSP_WEAK 0x02 // weak signal: the policy leaves the channel alone
#define LSP_PENDING 0x04 // a move it asked for is in flight
#define LSP_AUTO 0x08 // automatic channel moves are enabled at all

#define LSP_ADAPTIVE 0x10
#define LSP_INDEPENDENT_D 0x20
#define LSP_LINK4 0x40
#define LSP_LINK5 0x80
#define LS_BASE_LEN (9u + 4u * 25u + 1u + LS_LOG_MAX * 11u)
// Payload of the 0xB5 frame (see webusb_config.cpp for the wire layout). Returns bytes written, 0 if cap is
// too small.
#define LS_FRAME_LEN (LS_BASE_LEN + 4u * 8u + LS_SNAPSHOT_LEN + 1u)
size_t linkStatsBuildFrame(uint8_t *out, size_t cap, uint32_t now,
			   const LinkStatsPolicy &pol);
