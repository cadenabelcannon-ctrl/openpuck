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
	uint16_t recentBad = 0, recentTotal = 0;
	uint32_t since = 0, touched = 0;
	void sample(uint32_t db)
	{
		if (!db || db > 127)
			return;
		db <<= 16;
		avg = avg ? (63 * avg + db) / 64 : db;
		peak = (!peak || db < peak) ? db : (63 * peak + db) / 64;
	}
	void penalize(uint32_t now)
	{
		total = bad = 10;
		recentTotal = recentBad = 0;
		touched = now;
	}

	void packet(bool ok, uint32_t now = 0)
	{
		// A partial visit adds evidence. A complete active window
		// replaces the old estimate, including any expiry penalty.
		if (!recentTotal || now - touched >= 500u) {
			since = now;
			recentTotal = recentBad = 0;
		}
		touched = now;
		if (total >= 1024) {
			bad /= 2;
			total /= 2;
		}
		++total;
		++recentTotal;
		if (!ok) {
			++bad;
			++recentBad;
		}
		if ((ok && now - since > 500u) || recentTotal >= 1024) {
			total = recentTotal;
			bad = recentBad;
			recentTotal = recentBad = 0;
		}
	}

	unsigned loss(uint32_t now) const
	{
		if (!bad || !total)
			return 0;
		// Evaluate only at selection. With Q12 percent and <=1024
		// attempts, both products fit in 32 bits. Even 100% falls
		// below one whole point in 44 minutes.
		unsigned minutes = (now - touched) / 60000u;
		if (minutes >= 44)
			return 0;
		unsigned q = (100u << 12) * bad / total;
		for (unsigned i = 0; i < minutes && q >= 4096; ++i)
			q = q * 9 / 10;
		return q >> 12;
	}

	unsigned cost(unsigned quiet, unsigned distance, uint32_t now = 0) const
	{
		unsigned db = avg >> 16;
		return 1000u * ((distance < 17 ? 17 - distance : 0) +
				loss(now)) +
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
	uint8_t failedHome = 0;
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
	uint8_t pick(unsigned current, uint32_t now = 0)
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
			unsigned score = band(ch).cost(quiet, d, now);
			if (score <= best) {
				best = score;
				choice = ch;
			}
		}
		return choice;
	}
	void resetHistory(unsigned s)
	{
		history[s] = 0;
		failedHome &= ~(1u << s);
		pending &= ~(1u << s);
		alternate &= ~(1u << s);
	}
	void result(unsigned s, uint8_t ch, bool ok, bool retry, bool backup,
		    uint32_t now, bool firstBackup = false, bool empty = false)
	{
		if (s >= 4 || !primary(ch) || move.phase != Move::Idle)
			return;
		const unsigned bit = 1u << s;
		if (home[s] != ch || now - at[s] >= 500u) {
			resetHistory(s);
			home[s] = ch;
			at[s] = now;
		}
		pending &= ~bit;
		alternate &= ~bit;
		// Score actual home attempts, including the one that forced
		// a retry. Backup-only failures say nothing about home.
		if (retry && !firstBackup) {
			band(ch).packet(false, now);
			failedHome |= bit;
		}
		if (!backup) {
			band(ch).packet(ok, now);
			if (!ok)
				failedHome |= bit;
		}
		// One bit per completed exchange, even if a single fade
		// spanned several 4 ms frames. Keep polling at full rate.
		if (!ok)
			return;
		at[s] = now;
		history[s] = ((history[s] << 1) | !!(failedHome & bit)) & 2047;
		failedHome &= ~bit;
		// A matching empty ACK ends the gap in contact, but should
		// never by itself start a channel change.
		if (empty)
			return;
		if (backup)
			alternate |= bit;
		if (backup || __builtin_popcount(history[s]) >= 3)
			pending |= bit;
	}
	bool due(unsigned s, unsigned ch, uint32_t now) const
	{
		return s < 4 && home[s] == ch && (pending & (1u << s)) &&
		       now - at[s] < 50 && (!attempted || now - last >= 5000);
	}
	void finish(bool success, uint32_t now)
	{
		blocked = success ? 0 : move.to;
		if (!success)
			band(move.to).penalize(now);
		last = now;
		attempted = true;
		for (unsigned s = 0; s < 4; ++s)
			resetHistory(s);
		move.phase = Move::Idle;
	}
};
inline Engine &engine()
{
	static Engine e;
	return e;
}
}
