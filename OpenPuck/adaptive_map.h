#pragma once
#include "radio_search.h"

// Volatile and independent of the 14-entry flash journal. RSSI is a magnitude.
namespace adaptive
{
constexpr unsigned bands = 39;
inline bool primary(unsigned ch)
{
	return ch >= 4 && ch < 80 && !(ch & 1);
}
inline unsigned curve(unsigned x)
{
	x = x > 109 ? 109 : x;
	unsigned y = 0;
	for (unsigned bit = 1024; bit; bit >>= 1) {
		unsigned v = y | bit;
		if (v * v <= x * x * x)
			y = v;
	}
	return y;
}
struct Band {
	uint32_t avg = 0, peak = 0;
	uint16_t bad = 0, total = 0;
	void sample(uint32_t db)
	{
		if (!db || db > 127)
			return;
		db <<= 16;
		avg = avg ? (63 * avg + db) / 64 : db;
		peak = (!peak || db < peak) ? db : (63 * peak + db) / 64;
	}
	void packet(bool ok)
	{
		if (total >= 1024) {
			bad /= 2;
			total /= 2;
		}
		++total;
		if (!ok)
			++bad;
	}
	unsigned cost(unsigned quiet, unsigned distance) const
	{
		unsigned db = avg >> 16;
		return 1000u * ((distance < 17 ? 17 - distance : 0) +
				(total ? 100u * bad / total : 0)) +
		       500u * curve(quiet > db ? quiet - db : 0);
	}
};
struct Move {
	enum Phase : uint8_t { Idle, Send, Verify, Reverse };
	Phase phase = Idle;
	uint8_t slot = 0, from = 0, to = 0;
	uint32_t since = 0, sequence = 0;
	unsigned step = 0;
	bool wide = false;
	bool sending() const
	{
		return phase == Send || phase == Reverse;
	}
	uint8_t target() const
	{
		return phase == Reverse ? from : to;
	}
	uint8_t tune(uint32_t now)
	{
		if (!wide && now - since >= 10) {
			wide = true;
			step = 0;
		}
		uint8_t list[] = { phase == Reverse ? to : from, target(), 2,
				   80 };
		return list[step % (wide ? 4 : 2)];
	}
	void start(uint8_t s, uint8_t old, uint8_t dest, uint32_t now)
	{
		slot = s;
		from = old;
		to = dest;
		phase = Send;
		since = now;
		wide = false;
		step = 0;
	}
	enum Action { Wait, Retune, Commit, Restore };
	Action advance(uint32_t now, uint32_t seq, bool ack)
	{
		if (phase == Idle)
			return Wait;
		if (phase == Verify && seq != sequence)
			return Commit;
		if (phase == Reverse)
			return ack || now - since >= 510 ? Restore : Wait;
		if (phase == Send && ack) {
			sequence = seq;
			since = now;
			phase = Verify;
			return Retune;
		}
		if (now - since >= (phase == Verify ? 100u : 510u)) {
			phase = Reverse;
			wide = false;
			step = 0;
			since = now;
		}
		return Wait;
	}
};
struct Engine {
	Band air[bands];
	Move move;
	Search search[4];
	Reconcile hunt;
	uint16_t history[4] = {};
	uint8_t home[4] = {}, pending = 0, blocked = 0, alternate = 0;
	uint32_t at[4] = {}, last = 0;
	bool attempted = false;
	Band &band(unsigned ch)
	{
		return air[(ch - 4) / 2];
	}
	void sample(unsigned ch, unsigned db)
	{
		if (primary(ch) || ch == 80)
			band(ch).sample(db);
	}
	uint8_t pick(unsigned current)
	{
		unsigned quiet = 0, best = UINT32_MAX;
		for (auto &b : air)
			if ((b.avg >> 16) > quiet)
				quiet = b.avg >> 16;
		uint8_t choice = 0;
		for (unsigned ch = 4; ch < 80; ch += 2) {
			if (ch == current || ch == blocked || !band(ch).avg)
				continue;
			unsigned d = current ? (ch > current ? ch - current :
							       current - ch) :
					       17;
			unsigned score = band(ch).cost(quiet, d);
			if (score <= best) {
				best = score;
				choice = ch;
			}
		}
		return choice;
	}
	void result(unsigned s, uint8_t ch, bool ok, bool retry, bool backup,
		    uint32_t now, bool firstBackup = false)
	{
		if (s >= 4 || !primary(ch) || move.phase != Move::Idle)
			return;
		if (home[s] != ch || now - at[s] >= 500) {
			history[s] = 0;
			pending &= ~(1u << s);
		}
		home[s] = ch;
		at[s] = now;
		if (retry && !firstBackup)
			band(ch).packet(false);
		if (!backup)
			band(ch).packet(ok);
		history[s] = ((history[s] << 1) | retry) & 2047;
		if (backup && ok)
			alternate |= 1u << s;
		else
			alternate &= ~(1u << s);
		if (ok && (backup || __builtin_popcount(history[s]) >= 3))
			pending |= 1u << s;
		else
			pending &= ~(1u << s);
	}
	bool due(unsigned s, unsigned ch, uint32_t now) const
	{
		return s < 4 && home[s] == ch && (pending & (1u << s)) &&
		       now - at[s] < 50 && (!attempted || now - last >= 5000);
	}
	void finish(bool success, uint32_t now)
	{
		blocked = success ? 0 : move.to;
		if (!success) {
			band(move.to).total = band(move.to).bad = 10;
		}
		last = now;
		attempted = true;
		pending = 0;
		for (auto &h : history)
			h = 0;
		move.phase = Move::Idle;
	}
};
inline Engine &engine()
{
	static Engine e;
	return e;
}
}
