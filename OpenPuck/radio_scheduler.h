#pragma once
#include "radio_telemetry.h"
namespace transport
{
enum class State : uint8_t {
	Search,
	Healthy,
	Degrading,
	Recovery,
	Reacquire,
	Verify
};
struct Recovery {
	State state = State::Search;
	uint32_t last = 0;
	uint8_t streak = 0;
	bool seen = false;
	void observe(uint32_t now, bool fresh, bool replied, bool rescued)
	{
		if (fresh) {
			bool recovering = !seen || state != State::Healthy ||
					  rescued || now - last >= 12;
			if (!seen || now - last >= 12 || rescued)
				streak = 0;
			seen = true;
			last = now;
			if (streak < 5)
				++streak;
			state = recovering && streak < 5 ? State::Verify :
							   State::Healthy;
		} else if (seen) {
			streak = 0;
			const uint32_t gap = now - last;
			state = gap >= 1000 ? State::Search :
				replied	    ? State::Reacquire :
				gap >= 32   ? State::Recovery :
					      State::Degrading;
		}
	}
	bool priority() const
	{
		return state != State::Healthy && state != State::Search;
	}
	bool extraRetry(uint32_t now) const
	{
		// Half-rate beyond the normal retry horizon, leaving room for E1.
		return seen && now - last >= 300 && now - last < 1000 &&
		       ((now - last) / 4 % 2 == 0);
	}
};
enum class Job : uint8_t { None, Session, Discovery, Scan };
enum class Grant : uint8_t {
	Idle,
	Foreground,
	Startup,
	Handoff,
	Journal,
	Control,
	Async,
	Maintenance,
	Completion
};
struct Scheduler {
	Grant grant = Grant::Idle;
	bool (*leased)() = nullptr;
	// Only the scheduler may start foreground radio work. An async
	// operation retains its DMA lease across ticks and chained peers.
	template <class Busy, class Complete, class Foreground, class Radio,
		  class Background>
	void tick(Busy busy, Complete complete, Foreground before, Radio radio,
		  Background after)
	{
		if (grant != Grant::Idle)
			return;
		if (busy()) {
			grant = Grant::Completion;
			complete();
		} else {
			grant = Grant::Foreground;
			before();
			if (!busy())
				radio();
			if (!busy()) {
				grant = Grant::Maintenance;
				after();
			}
		}
		grant = Grant::Idle;
	}
	template <class Fn> bool run(Grant owner, Fn job)
	{
		if (grant != Grant::Foreground || (leased && leased()))
			return false;
		grant = owner;
		job();
		grant = Grant::Foreground;
		return !leased || !leased();
	}

	Recovery link[4];
	// Poll order may be phase-locked to alternate E1 types. Rotate each
	// independently so a two- or four-bond search cannot starve a peer.
	uint8_t cursor[2] = {};
	int advertise(bool disc, uint8_t mask, int preferred, bool lock)
	{
		if (lock)
			return preferred;
		auto &pos = cursor[disc];
		for (unsigned i = 0; i < 4; i++) {
			const auto slot = pos;
			pos = (pos + 1) & 3;
			if (mask & (1u << slot))
				return slot;
		}
		return -1;
	}
	// Ibex leaves the private map after about 500 ms. Give an overdue
	// shared E1 to that bond, without raising the discovery rate.
	static bool rendezvous(uint32_t age, uint32_t sinceDisc, bool connected,
			       bool eligible, bool moving, bool room)
	{
		return eligible && !connected && room && age >= 500 &&
		       age < 1500 && (age < 1000 || moving) &&
		       sinceDisc >= (age < 1000 ? 40u : 8u);
	}
	bool rescue = false, tripped = false;
	uint8_t failures = 0, reason = 0;
	void fault(uint8_t kind)
	{
		if (!kind) {
			failures = 0;
			return;
		}
		if (failures < 255)
			++failures;
		if (rescue && failures >= 3 && !tripped) {
			tripped = true;
			reason = kind;
		}
	}
	void reset()
	{
		tripped = false;
		failures = reason = 0;
	}
	// Reserve room for the timeout, service latency and next TIMER compare.
	Job choose(unsigned slot, bool connected, bool focus,
		   uint32_t sessionAge, uint32_t discoveryAge, bool scan,
		   bool small, bool large) const
	{
		if (slot >= 4 || !small)
			return Job::None;
		bool urgent = link[slot].priority();
		bool e1 = sessionAge >= (connected ? (urgent ? 12u : 25u) :
					 focus	   ? 12u :
						     8u);
		bool disc = discoveryAge >= (connected ? (urgent ? 64u : 200u) :
					     focus     ? 40u :
							 8u);
		if (disc && large && (!e1 || discoveryAge > sessionAge))
			return Job::Discovery;
		if (e1)
			return Job::Session;
		if (scan && connected && !urgent && large)
			return Job::Scan;
		return Job::None;
	}
};
inline Scheduler &scheduler()
{
	static Scheduler instance;
	return instance;
}
inline void report(uint8_t *p, uint8_t slot, uint8_t lock = 0, uint8_t ch = 0)
{
	const auto &s = scheduler();
#if defined(OPK_BOARD_MDBT50Q_CX_40) && OPK_BOARD_MDBT50Q_CX_40
	constexpr uint8_t target = 8;
#else
	constexpr uint8_t target = 4;
#endif
	stats().save(p, slot, target | (s.rescue ? 1 : 0) | (s.tripped ? 2 : 0),
		     s.reason, lock, ch);
}
}
