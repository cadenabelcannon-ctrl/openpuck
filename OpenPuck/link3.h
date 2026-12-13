// Link3 timing and input handoff. No peripheral dependencies so the
// firmware and the host replay tests use the same rules.
#pragma once
#include "poll_plan.h"

enum class Link3Stage : uint8_t { Idle, Poll, Retry, Relay };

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
		// timer must hand control back to software polling.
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
