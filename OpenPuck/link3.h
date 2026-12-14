// Link3 timing and input handoff. No peripheral dependencies so the
// firmware and the host replay tests use the same rules.
#pragma once
#include "poll_plan.h"

enum class Link3Stage : uint8_t {
	Idle,
	Poll,
	Retry,
	Relay,
	Beacon,
	Discovery,
	Handoff,
	Survey
};

// D serves one active controller. Search every stored pairing at
// startup and after loss, without probing idle slots during play.
struct Link3Slots {
	uint8_t cursor = 0;

	int pick(uint8_t saved, uint8_t live)
	{
		const uint8_t candidates = (saved & live) ? saved & live :
							    saved;
		for (int i = 0; i < 4; ++i) {
			uint8_t k = (cursor + i) & 3;
			if (candidates & (1u << k)) {
				cursor = live & (1u << k) ? k : (k + 1) & 3;
				return k;
			}
		}
		return -1;
	}
};

// A missing controller and a failed peripheral need different handling.
// Only a peripheral fault delays the next attempt. Keep the original
// cadence through air loss and count a burst once per previously live slot.
struct Link3Recovery {
	uint8_t misses[4] = {};
	uint8_t seen = 0, searching = 0;
	bool used = false, paused = false;
	uint32_t faultAt = 0, backoff = 0;

	bool ready(uint32_t now) const
	{
		return !paused && (!backoff || now - faultAt >= backoff);
	}

	void fault(uint32_t now)
	{
		faultAt = now;
		backoff = !backoff ? 32u : backoff < 512u ? backoff * 2u : 512u;
	}

	bool finish(uint8_t slot, bool replied)
	{
		const uint8_t bit = 1u << slot;
		used = true;
		if (replied) {
			// A new active slot supersedes the disconnected one.
			seen = bit;
			searching = 0;
			misses[slot] = 0;
		} else if ((seen & bit) && !(searching & bit) &&
			   ++misses[slot] == 8) {
			searching |= bit;
			return true;
		}
		return false;
	}

	uint8_t status() const
	{
		return POLL_ASYNC | 64u | (used ? 4u : 0u) |
		       (backoff ? 8u : 0u) | (paused || searching ? 16u : 0u) |
		       (seen ? 32u : 0u);
	}
};

struct Link3Window {
	uint32_t armedMs, launch, deadline;

	// CRC events belong to RX. DISABLED and END also fire on TX.
	enum State { Pending, Reply, Timeout, Fault };
	State inspect(uint32_t now, uint32_t wallMs, bool launched, bool turned,
		      bool disabled, bool crc) const
	{
		if (launched && turned && disabled && crc)
			return Reply;
		if (launched && turned && disabled &&
		    (int32_t)(now - deadline) >= 0)
			return Timeout;
		// The wall clock is independent of TIMER1. Even a dead
		// timer must release the transaction for another D attempt.
		if (wallMs - armedMs >= 6u || (int32_t)(now - deadline) >= 200)
			return Fault;
		return Pending;
	}
};

struct Link3Cycle {
	Link3Stage stage = Link3Stage::Idle;
	uint8_t slot, channel, pid, opcode;
	uint32_t seq, f1;
	bool recovery;
	uint16_t retryOffset;

	// Spread retries across an interference burst. Reserve the complete
	// timeout plus a service margin before the next 4 ms launch.
	uint16_t spread() const
	{
		return ((pid * 3u) & 3u) * 160u;
	}
	static bool focus(uint32_t elapsed)
	{
		return elapsed < 1000u;
	}

	void begin(uint8_t k, uint8_t ch, uint8_t id, uint32_t input,
		   uint32_t replies)
	{
		stage = Link3Stage::Poll;
		slot = k;
		channel = ch;
		pid = id;
		opcode = 0xe3;
		seq = input;
		f1 = replies;
		recovery = false;
		retryOffset = 0;
	}

	bool retry(bool got, bool live, bool room)
	{
		if (stage != Link3Stage::Poll || got || !live || !room)
			return false;
		stage = Link3Stage::Retry;
		return true;
	}

	uint8_t tag() const
	{
		return stage == Link3Stage::Relay ? relayS1(pid) : pollS1(pid);
	}
};

// Keep complete digital states for taps between two host reads. Analog
// and IMU data always come directly from the latest decoded sample.
// Drop history after a stalled endpoint instead of replaying old presses.
struct Link3Buttons {
	struct Change {
		uint32_t bits, us;
	};
	Change pending[4];
	uint32_t seen = 0;
	uint8_t head = 0, count = 0;

	void reset(uint32_t bits = 0)
	{
		head = count = 0;
		seen = bits;
	}

	bool push(uint32_t bits, uint32_t now)
	{
		if (bits == seen)
			return false;
		seen = bits;
		if (count == 4) {
			reset(bits);
			return true;
		}
		pending[(head + count) % 4] = { bits, now };
		++count;
		return false;
	}

	uint32_t pop(uint32_t current, uint32_t now)
	{
		if (!count || now - pending[head].us >= 20000u) {
			reset(current);
			return current;
		}
		uint32_t bits = pending[head].bits;
		head = (head + 1) % 4;
		--count;
		return bits;
	}
};

struct Link3Pacer {
	uint32_t next = 0;
	bool valid = false;

	bool due(uint32_t now)
	{
		if (valid && next != now && next - now <= PollPlan::period)
			return false;
		// Skip missed frames after host stalls. Small service jitter
		// does not accumulate across consecutive 4 ms frames.
		next = (valid && now - next < 1000u ? next : now) +
		       PollPlan::period;
		valid = true;
		return true;
	}
};
