// Link5 decisions have no peripheral dependencies. Durations use unsigned
// subtraction so millis() wrapping cannot strand a trial.
#pragma once
#include <stdint.h>

namespace spectrum
{
enum Feature : uint8_t {
	Startup = 1,
	Background = 2,
	Timing = 4,
	Rollback = 8,
	Memory = 16,
	Moves = 32
};
constexpr uint8_t pool[] = { 18, 20, 22, 34, 42, 46, 52,
			     56, 68, 70, 72, 74, 76, 80 };
constexpr unsigned bands = sizeof(pool);
constexpr unsigned reportSize = 108;
inline int index(uint8_t ch)
{
	for (unsigned i = 0; i < bands; i++)
		if (pool[i] == ch)
			return i;
	return -1;
}

// RSSI is the magnitude of a negative dBm reading. Use the second
// loudest of eight to reject one spike without averaging away bursts.
struct Band {
	uint8_t samples[8] = {}, cursor = 0, count = 0;
	uint32_t last = 0, failed = 0;
	bool excluded = false;
	void add(uint8_t db, uint32_t now)
	{
		if (!db || db > 127)
			return;
		if (now - last > 15000u)
			count = cursor = 0;
		last = now;
		samples[cursor] = db;
		cursor = (cursor + 1) % 8;
		if (count < 8)
			count++;
	}
	uint8_t floorDb(uint32_t now) const
	{
		if (count < 5 || now - last > 45000u)
			return 0;
		uint8_t first = 255, second = 255;
		for (unsigned i = 0; i < count; i++) {
			uint8_t x = samples[i];
			if (x < first) {
				second = first;
				first = x;
			} else if (x < second)
				second = x;
		}
		return second;
	}
	bool blocked(uint32_t now) const
	{
		return excluded && now - failed < 120000u;
	}
	void ban(uint32_t now)
	{
		excluded = true;
		failed = now;
	}
};

struct Retry {
	uint16_t tries[4] = {}, hits[4] = {};
	uint32_t total[4] = {}, wins[4] = {};
	uint8_t cursor = 0, step = 0;
	void forget()
	{
		for (int i = 0; i < 4; i++)
			tries[i] = hits[i] = 0;
		step = cursor = 0;
	}
	uint8_t best() const
	{
		uint8_t pick = 0;
		for (unsigned i = 1; i < 4; i++)
			if ((hits[i] + 2u) * (tries[pick] + 4u) >
			    (hits[pick] + 2u) * (tries[i] + 4u))
				pick = i;
		return pick;
	}
	// Explore independently of the two-bit packet ID. A burst of missing
	// replies should not lock the next burst to one delay forever.
	uint8_t next()
	{
		for (unsigned i = 0; i < 4; i++)
			if (tries[i] < 8)
				return (cursor++) & 3;
		if ((++step & 3) == 0)
			return (cursor++) & 3;
		return best();
	}
	void observe(uint8_t arm, bool fresh)
	{
		if (arm > 3)
			return;
		if (tries[arm] >= 128) {
			for (int i = 0; i < 4; i++) {
				tries[i] /= 2;
				hits[i] /= 2;
			}
		}
		tries[arm]++;
		hits[arm] += fresh;
		total[arm]++;
		wins[arm] += fresh;
	}
};

struct Score {
	uint32_t polls = 0, lost = 0, stutters = 0, freezes = 0;
	void add(const Score &b)
	{
		polls += b.polls;
		lost += b.lost;
		stutters += b.stutters;
		freezes += b.freezes;
	}
	uint32_t loss() const
	{
		return polls ? lost * 1000ULL / polls : 0;
	}
	uint32_t cost() const
	{
		return polls ? (lost + stutters * 12u + freezes * 24u) *
				       1000ULL / polls :
			       0;
	}
};
struct Window {
	Score slices[5];
	uint32_t start = 0;
	uint8_t pos = 0;
	void tick(uint32_t now)
	{
		if (now - start >= 20000u) {
			*this = Window();
			start = now;
			return;
		}
		while (now - start >= 4000u) {
			start += 4000u;
			pos = (pos + 1) % 5;
			slices[pos] = Score();
		}
	}
	Score sum() const
	{
		Score a;
		for (const auto &s : slices)
			a.add(s);
		return a;
	}
};

struct Control {
	Band air[bands];
	Retry retry;
	Window recent;
	Score before, residence;
	uint32_t since = 0, lastFresh = 0, lastRequest = 0, scans = 0,
		 skips = 0;
	uint8_t current = 0, owner = 255, prior = 0, wanted = 0, origin = 0,
		flags = 0;
	uint8_t attempts = 0, moved = 0, returns = 0, failures = 0,
		remembered = 0;
	uint8_t startCh = 0, bootSweeps = 0, lastFrom = 0, lastTo = 0,
		oldDb = 0, newDb = 0;
	bool hasInput = false, undo = false, trial = false, returnDue = false;
	void resetWindow(uint8_t ch, uint32_t now)
	{
		current = ch;
		since = now;
		hasInput = false;
		recent = Window();
		recent.start = now;
		residence = Score();
		retry.forget();
	}
	void observe(uint8_t slot, uint8_t ch, uint32_t now, bool fresh,
		     bool lossGap)
	{
		if (slot != owner) {
			if (!fresh)
				return;
			owner = slot;
			trial = returnDue = false;
			resetWindow(ch, now);
		}
		if (ch != current ||
		    (!fresh && (!hasInput || now - lastFresh > 1000u)))
			return;
		if (fresh && hasInput && now - lastFresh >= 2500u) {
			resetWindow(ch, now);
			trial = returnDue = false;
		}
		recent.tick(now);
		Score a;
		a.polls = 1;
		a.lost = !fresh;
		if (fresh) {
			a.stutters = hasInput && lossGap;
			a.freezes = a.stutters && now - lastFresh >= 100u;
			lastFresh = now;
			hasInput = true;
		}
		recent.slices[recent.pos].add(a);
		residence.add(a);
	}
	uint8_t candidate(uint8_t ch, uint32_t now, uint16_t avoid,
			  uint16_t good) const
	{
		const int i = index(ch);
		if (i < 0)
			return 0;
		uint8_t baseline = air[i].floorDb(now);
		if (!baseline)
			return 0;
		uint8_t pick = 0;
		int top = -1;
		for (unsigned k = 0; k < bands; k++) {
			if ((avoid & (1u << k)) || air[k].blocked(now))
				continue;
			uint8_t db = air[k].floorDb(now);
			int delta = pool[k] > ch ? pool[k] - ch : ch - pool[k];
			if (delta < 6 || db < baseline + 6)
				continue;
			int score = db + ((good & (1u << k)) ? 4 : 0) +
				    (delta > 10 ? 1 : 0);
			if (score > top) {
				pick = pool[k];
				top = score;
			}
		}
		return pick;
	}
	// Evaluate a completed move on observed delivery, even if the
	// spectrum measurements still look favorable.
	uint8_t decide(uint32_t now, uint16_t avoid, uint16_t good,
		       bool neutral)
	{
		recent.tick(now);
		if (!(flags & Moves) || wanted || !hasInput ||
		    index(current) < 0)
			return 0;
		if (trial) {
			if (!(flags & Rollback) || now - since > 60000u) {
				trial = returnDue = false;
			} else if (now - since >= 6000u &&
				   residence.polls >= 1000) {
				const bool worse =
					residence.cost() >
						before.cost() + 25u &&
					residence.cost() * 4 >
						before.cost() * 5 &&
					(residence.freezes >= 2 ||
					 residence.loss() >
						 before.loss() + 60u);
				returnDue = worse;
				if (returnDue && neutral &&
				    now - lastFresh <= 60u &&
				    index(prior) >= 0 &&
				    !(avoid & (1u << index(prior))))
					return prior;
				if (!worse && now - since >= 20000u)
					trial = false;
			}
			if (trial)
				return 0;
		}
		if (!neutral || now - lastFresh > 60u || now - since < 10000u ||
		    attempts >= 3 || (attempts && now - lastRequest < 45000u))
			return 0;
		const auto q = recent.sum();
		if (q.polls < 1800 || q.stutters < 3)
			return 0;
		return candidate(current, now, avoid, good);
	}
	void request(uint8_t dest, uint32_t now)
	{
		undo = trial && returnDue && dest == prior;
		if (!undo) {
			attempts++;
			before = recent.sum();
		}
		lastRequest = now;
		origin = lastFrom = current;
		wanted = lastTo = dest;
		oldDb = index(current) >= 0 ? air[index(current)].floorDb(now) :
					      0;
		newDb = index(dest) >= 0 ? air[index(dest)].floorDb(now) : 0;
	}
	void settle(uint8_t actual, uint32_t now)
	{
		if (!wanted) {
			if (current != actual) {
				trial = returnDue = false;
				resetWindow(actual, now);
			}
			return;
		}
		if (wanted == actual) {
			moved++;
			if (undo)
				returns++;
			prior = origin;
			trial = !undo && (flags & Rollback);
			if (index(origin) >= 0)
				air[index(origin)].ban(now);
		} else {
			failures++;
			trial = false;
			if (index(wanted) >= 0)
				air[index(wanted)].ban(now);
		}
		wanted = 0;
		returnDue = false;
		lastRequest = now;
		resetWindow(actual, now);
	}
	uint8_t preference(uint32_t now) const
	{
		if (!(flags & Memory))
			return 0;
		if (!trial && !wanted && index(current) >= 0 && hasInput &&
		    now - since >= 60000u && residence.polls >= 14000u &&
		    residence.loss() <= 20u && residence.freezes == 0 &&
		    residence.stutters <= 2)
			return current;
		if (remembered == current &&
		    (residence.freezes >= 3 || residence.loss() > 100u))
			return 0;
		if (index(remembered) >= 0 &&
		    !air[index(remembered)].blocked(now))
			return remembered;
		return 0;
	}
};
}
