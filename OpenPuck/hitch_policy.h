// The stock recovery watches average delivery. This optional policy
// reacts to shorter bursts of missed replies. The caller supplies only
// journal-approved alternatives and excludes polling stalls and stale data.
//
// A strong average can hide bursts long enough to freeze several
// frames. Compare loss rates with confidence bounds, back off after
// unhelpful moves and leave weak signals alone. Inputs come from the
// caller so host tests can replay the same decisions without a radio.
#pragma once
#include <stdint.h>

#define HP_CH_MIN 4
#define HP_CH_MAX 80
#define HP_CH_COUNT \
	39 // HP_CH_MIN..HP_CH_MAX step 2, the set the firmware may recover onto

// Recent-history span the current channel is judged on.
#define HP_RECENT_S 20u
// Hitches within HP_RECENT_S before a move is even considered: the problem must be felt, not just measured.
#define HP_TRIGGER_HITCHES 2u
#define HP_MIN_RESIDENCY_MS 10000u
// How long to stay after a move before judging whether it helped.
#define HP_JUDGE_MS 30000u
#define HP_BASE_COOLDOWN_MS 30000u
#define HP_MAX_COOLDOWN_MS 600000u
// A move must be expected to at least halve the hitch rate...
#define HP_IMPROVE 0.5f
// ...and counts as futile unless it actually got the rate under 70% of where it was.
#define HP_FUTILE 0.7f
// Trying a never-measured channel is only worth it once hitches are clearly frequent (per minute).
#define HP_EXPLORE_MIN_PER_MIN 1.0f
// Width of the "beyond reasonable doubt" bounds, in standard deviations of a Poisson count.
#define HP_Z 1.5f
// Within ~10 dB of the nRF52840's 2 Mbps sensitivity (-89 dBm) losses come from range, not the channel. Once
// weak, it takes a clearly stronger signal to count as strong again: averages taken only over replies that got
// through read high, and a link hovering at the edge mustn't flicker between modes.
#define HP_WEAK_DBM (-80)
#define HP_STRONG_DBM (-75)
#define HP_RSSI_S 60u // seconds of reply RSSI averaged
// Total-failure backstop, identical to 0.9.67: delivery under 55% for 3 straight seconds.
#define HP_FAIL_PERMILLE 550u
#define HP_FAIL_WINDOWS 3u
// Longest the backstop defers to back-off before moving anyway.
#define HP_BACKSTOP_MAX_WAIT_MS 60000u
// Measurements fade so a channel that was busy earlier gets another chance once its history is stale.
#define HP_DECAY_MS 300000u
// A channel whose move failed outright is avoided for this long.
#define HP_FAILED_AVOID_MS 300000u

struct HpChannel {
	uint16_t seconds; // seconds of residence measured (decays)
	uint16_t hitches; // hitches during that residence (decays)
	uint32_t avoidUntilMs; // failed move -> skip until then
};

class HitchPolicy {
    public:
	void begin(uint8_t startCh, uint32_t now);
	// A loss gap ends on the first fresh report after missed replies.
	void notePoll(bool replied, int8_t rssiDbm, bool lossGap);
	// Call at least once per second. Returns the channel to move to, or 0 to stay. canAct = false keeps the
	// bookkeeping going while the caller couldn't start a move anyway (another move in flight, several
	// controllers live, ...).
	uint8_t tick(uint32_t now, bool canAct, uint64_t eligible);
	// The caller completed (ok) or rolled back (!ok) a move this policy asked for.
	void hopped(uint8_t ch, uint32_t now, bool ok);
	// Something else moved the link (the 0.9.67 recovery, a manual hop, the journal builder).
	void externalMove(uint8_t ch, uint32_t now);
	// Polls were not fed for a while: the next reply must not count the gap as a hitch.
	void suspend()
	{
		m_haveReply = false;
	}
	// Off when the caller keeps its own total-failure recovery (the firmware's 0.9.67 path).
	void setBackstop(bool on)
	{
		m_backstopOn = on;
	}

	uint8_t channel() const
	{
		return m_ch;
	}
	uint32_t recentHitches() const;
	bool weakSignal() const
	{
		return m_weak;
	}
	uint8_t futileHops() const
	{
		return m_futile;
	}

    private:
	static int idxOf(uint8_t ch);
	static uint8_t chOf(int idx);
	bool known(int idx) const;
	// hitches per minute: plausible lower / upper bounds given how long the channel was watched
	float rateLo(int idx) const;
	float rateHi(int idx) const;
	uint8_t pickTarget(float curLo, bool backstop, uint32_t now);
	void closeSecond();
	void decay(uint32_t now);
	void armCooldown();

	HpChannel m_chs[HP_CH_COUNT];
	uint8_t m_ch = 18;
	uint32_t m_arrivedMs = 0, m_secStartMs = 0;
	uint64_t m_eligible = 0;
	bool m_haveReply = false;

	// per-second accumulators and the recent ring
	uint16_t m_secPolls = 0, m_secReplies = 0, m_secHitches = 0;
	int32_t m_secRssiSum = 0;
	uint16_t m_secRssiN = 0;
	uint8_t m_ringHitches[HP_RECENT_S] = {};
	int8_t m_ringRssi[HP_RSSI_S] = {}; // 0 = no data that second
	uint8_t m_ringPos = 0, m_rssiPos = 0;
	bool m_weak = false;
	uint8_t m_failStreak = 0;

	// this residence only
	uint16_t m_resSeconds = 0, m_resHitches = 0;

	// move bookkeeping
	uint32_t m_cooldownUntilMs = 0;
	uint8_t m_futile = 0;
	bool m_judgePending = false;
	bool m_escapeUsed = false;
	bool m_backstopOn = true;
	bool m_backstopDecided =
		false; // backstop already moved (or tried) from this residence
	uint32_t m_rollbackUntilMs = 0;
	float m_rateBefore = 0; // per minute, on the channel we left
	uint32_t m_lastDecayMs = 0;
};

// Only fill an empty journal shortlist. Ambient samples are magnitudes
// of negative dBm, so a larger number means a quieter channel.
struct Link4Targets {
	uint64_t good = 0;
	uint8_t probe = 0, quiet = 0, distance = 0;
	void add(uint8_t current, uint8_t ch, bool proven, bool unknown,
		 bool failed, uint8_t noise)
	{
		if (current == ch || failed || ch < HP_CH_MIN ||
		    ch > HP_CH_MAX || (ch & 1))
			return;
		if (proven) {
			good |= channelBit(ch);
			return;
		}
		uint8_t delta = current > ch ? current - ch : ch - current;
		if (!unknown || delta <= 10)
			return;
		if (!probe || noise > quiet ||
		    (noise == quiet && delta > distance)) {
			probe = ch;
			quiet = noise;
			distance = delta;
		}
	}
	static uint64_t channelBit(uint8_t ch)
	{
		return 1ULL << ((ch - HP_CH_MIN) / 2);
	}
	uint64_t shortlist(bool allowProbe, uint32_t recent) const
	{
		if (good)
			return good;
		return allowProbe && recent >= 3 && probe ? channelBit(probe) :
							    0;
	}
};
