#pragma once

static uint32_t rfChannelJournalCrc32(const void *data, size_t len)
{
	return radioCrc(data, len);
}

static uintptr_t rfChannelJournalBase()
{
	return (uintptr_t)&g_rfChannelJournalGuard[0];
}

static uintptr_t rfChannelJournalSlotAddress(uint16_t slot)
{
	const uint16_t page = slot / RF_CHANNEL_JOURNAL_RECORDS_PER_PAGE;
	const uint16_t inPage = slot % RF_CHANNEL_JOURNAL_RECORDS_PER_PAGE;
	return rfChannelJournalBase() +
	       (uintptr_t)page * RF_CHANNEL_JOURNAL_PAGE_BYTES +
	       (uintptr_t)inPage * sizeof(RfChannelJournalRecord);
}

static bool rfChannelJournalSequenceNewer(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b) > 0;
}

static bool rfChannelJournalSlotErased(uint16_t slot)
{
	const volatile uint32_t *p =
		(const volatile uint32_t *)rfChannelJournalSlotAddress(slot);
	for (uint8_t i = 0; i < sizeof(RfChannelJournalRecord) / 4u; i++)
		if (p[i] != 0xFFFFFFFFu)
			return false;
	return true;
}

static bool rfChannelJournalReadValid(uint16_t slot,
				      RfChannelJournalRecord *out)
{
	if (!out)
		return false;
	memcpy(out, (const void *)rfChannelJournalSlotAddress(slot),
	       sizeof *out);
	if (out->magic != RF_CHANNEL_JOURNAL_MAGIC ||
	    out->commit != RF_CHANNEL_JOURNAL_COMMIT ||
	    out->format != RF_CHANNEL_JOURNAL_FORMAT ||
	    out->poolCount != RF_CHANNEL_HISTORY_POOL_COUNT)
		return false;
	return out->crc32 ==
	       rfChannelJournalCrc32(out,
				     offsetof(RfChannelJournalRecord, crc32));
}

static void rfChannelJournalCheckSoftDevice()
{
	if (g_channelJournalSoftDeviceChecked)
		return;
	g_channelJournalSoftDeviceChecked = true;
	uint8_t enabled = 0;
	if (sd_softdevice_is_enabled(&enabled) != NRF_SUCCESS)
		enabled = 1;
	g_channelJournalSoftDeviceEnabled = enabled != 0;
}

static bool rfChannelJournalTimerReady()
{
	// TIMER3 is the hardware-validated 16-MHz RF timing substrate retained from
	// Channel-history flash timing borrows only unused CC[5]; CC[0..4] and PPI13..16 remain
	// untouched. Never initialize/reconfigure the timer here: if the retained
	// timing substrate is unavailable, live persistence fails closed to offline.
	return NRF_TIMER3->MODE ==
		       (TIMER_MODE_MODE_Timer << TIMER_MODE_MODE_Pos) &&
	       NRF_TIMER3->BITMODE == (TIMER_BITMODE_BITMODE_32Bit
				       << TIMER_BITMODE_BITMODE_Pos) &&
	       NRF_TIMER3->PRESCALER == 0u;
}

static bool rfChannelJournalCaptureTicks(uint32_t *ticks)
{
	if (!ticks || !rfChannelJournalTimerReady())
		return false;
	NRF_TIMER3->TASKS_CAPTURE[5] = 1;
	*ticks = NRF_TIMER3->CC[5];
	return true;
}

static bool rfChannelJournalProgramWord(uintptr_t address, uint32_t value,
					uint32_t *durationUs,
					bool *durationValid)
{
	rfChannelJournalCheckSoftDevice();
	if (durationUs)
		*durationUs = 0;
	if (durationValid)
		*durationValid = false;
	if (g_channelJournalSoftDeviceEnabled || (address & 3u) != 0u ||
	    *(const volatile uint32_t *)address != 0xFFFFFFFFu)
		return false;

	uint32_t t0Ticks = 0;
	const bool haveHiRes = rfChannelJournalCaptureTicks(&t0Ticks);
	const uint32_t primask = __get_PRIMASK();
	__disable_irq();
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen;
	while (!NRF_NVMC->READY) {
	}
	*(volatile uint32_t *)address = value;
	while (!NRF_NVMC->READY) {
	}
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
	while (!NRF_NVMC->READY) {
	}
	uint32_t t1Ticks = 0;
	const bool haveHiResEnd = haveHiRes &&
				  rfChannelJournalCaptureTicks(&t1Ticks);
	if (!primask)
		__enable_irq();

	if (haveHiResEnd) {
		const uint32_t dtTicks = (uint32_t)(t1Ticks - t0Ticks);
		const uint32_t dtUs =
			(dtTicks + RF_CHANNEL_JOURNAL_TIMER3_TICKS_PER_US -
			 1u) /
			RF_CHANNEL_JOURNAL_TIMER3_TICKS_PER_US;
		if (durationUs)
			*durationUs = dtUs;
		if (durationValid)
			*durationValid = true;
	}
	return *(const volatile uint32_t *)address == value;
}

static bool rfChannelJournalErasePage(uint8_t page)
{
	rfChannelJournalCheckSoftDevice();
	if (g_channelJournalSoftDeviceEnabled ||
	    page >= RF_CHANNEL_JOURNAL_PAGE_COUNT)
		return false;
	const uintptr_t address =
		rfChannelJournalBase() +
		(uintptr_t)page * RF_CHANNEL_JOURNAL_PAGE_BYTES;
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Een;
	while (!NRF_NVMC->READY) {
	}
	NRF_NVMC->ERASEPAGE = (uint32_t)address;
	while (!NRF_NVMC->READY) {
	}
	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren;
	while (!NRF_NVMC->READY) {
	}
	const volatile uint32_t *p = (const volatile uint32_t *)address;
	for (uint16_t i = 0; i < RF_CHANNEL_JOURNAL_PAGE_BYTES / 4u; i++)
		if (p[i] != 0xFFFFFFFFu)
			return false;
	return true;
}

static int16_t rfChannelJournalFindFreeSlot()
{
	for (uint16_t slot = 0; slot < RF_CHANNEL_JOURNAL_TOTAL_RECORDS; slot++)
		if (rfChannelJournalSlotErased(slot))
			return (int16_t)slot;
	return -1;
}

static void rfChannelJournalLoad()
{
	if (g_channelHistoryPersistentLoaded)
		return;
	g_channelHistoryPersistentLoaded = true;
	rfChannelJournalCheckSoftDevice();
	const uintptr_t base = rfChannelJournalBase();
	if (base != (uintptr_t)RF_CHANNEL_JOURNAL_BASE ||
	    (base & (RF_CHANNEL_JOURNAL_PAGE_BYTES - 1u)) != 0u ||
	    rfChannelJournalFlashUsedEnd() > base) {
		g_channelJournalLiveWriteUnsafe = true;
		return;
	}
	RfChannelJournalRecord latest = {};
	bool haveLatest = false;
	for (uint16_t slot = 0; slot < RF_CHANNEL_JOURNAL_TOTAL_RECORDS;
	     slot++) {
		RfChannelJournalRecord rec = {};
		if (!rfChannelJournalReadValid(slot, &rec))
			continue;
		if (!haveLatest || rfChannelJournalSequenceNewer(
					   rec.sequence, latest.sequence)) {
			latest = rec;
			g_channelJournalLatestSlot = (int16_t)slot;
			haveLatest = true;
		}
	}
	if (haveLatest) {
		memcpy(g_channelHistoryPersistentWorstPct, latest.worstPct,
		       sizeof g_channelHistoryPersistentWorstPct);
		memcpy(g_channelHistoryPersistentMeanPct, latest.meanPct,
		       sizeof g_channelHistoryPersistentMeanPct);
		memcpy(g_channelHistoryPersistentConfidence, latest.confidence,
		       sizeof g_channelHistoryPersistentConfidence);
		memcpy(g_channelHistoryPersistentTrials, latest.trials,
		       sizeof g_channelHistoryPersistentTrials);
		memcpy(g_channelHistoryPersistentPenalty, latest.penalty,
		       sizeof g_channelHistoryPersistentPenalty);
		memcpy(g_channelHistoryPersistentRecentOrder,
		       latest.recentOrder,
		       sizeof g_channelHistoryPersistentRecentOrder);
		g_channelHistoryPersistentOrderCounter = latest.orderCounter;
		g_channelJournalSequence = latest.sequence;
	}
	g_channelJournalFreeSlot = rfChannelJournalFindFreeSlot();
}

static void rfChannelJournalBuildRecord(RfChannelJournalRecord *rec)
{
	memset(rec, 0, sizeof *rec);
	rec->magic = RF_CHANNEL_JOURNAL_MAGIC;
	rec->sequence = g_channelJournalSequence + 1u;
	rec->format = RF_CHANNEL_JOURNAL_FORMAT;
	rec->poolCount = RF_CHANNEL_HISTORY_POOL_COUNT;
	rec->orderCounter = g_channelHistoryPersistentOrderCounter;
	memcpy(rec->worstPct, g_channelHistoryPersistentWorstPct,
	       sizeof rec->worstPct);
	memcpy(rec->meanPct, g_channelHistoryPersistentMeanPct,
	       sizeof rec->meanPct);
	memcpy(rec->confidence, g_channelHistoryPersistentConfidence,
	       sizeof rec->confidence);
	memcpy(rec->trials, g_channelHistoryPersistentTrials,
	       sizeof rec->trials);
	memcpy(rec->penalty, g_channelHistoryPersistentPenalty,
	       sizeof rec->penalty);
	memcpy(rec->recentOrder, g_channelHistoryPersistentRecentOrder,
	       sizeof rec->recentOrder);
	rec->crc32 = rfChannelJournalCrc32(rec, offsetof(RfChannelJournalRecord,
							 crc32));
	rec->commit = RF_CHANNEL_JOURNAL_COMMIT;
}

static bool rfChannelJournalStartWrite()
{
	if (g_channelJournalJobActive || g_channelJournalFreeSlot < 0)
		return false;
	rfChannelJournalBuildRecord(&g_channelJournalJob);
	g_channelJournalJobSlot = g_channelJournalFreeSlot;
	g_channelJournalJobWord = 0;
	g_channelJournalJobGeneration = g_channelHistoryPersistentGeneration;
	g_channelJournalLastWordUs = 0;
	g_channelJournalJobActive = true;
	return true;
}

static void rfChannelJournalFinishWrite(uint32_t now)
{
	RfChannelJournalRecord verify = {};
	const bool valid =
		rfChannelJournalReadValid((uint16_t)g_channelJournalJobSlot,
					  &verify) &&
		verify.sequence == g_channelJournalJob.sequence;
	if (!valid) {
		g_channelJournalJobActive = false;
		g_channelJournalFreeSlot = rfChannelJournalFindFreeSlot();
		return;
	}
	g_channelJournalSequence = verify.sequence;
	g_channelJournalLatestSlot = g_channelJournalJobSlot;
	g_channelHistoryPersistentWrites++;
	g_channelHistoryPersistentLastWriteMs = now;
	if (g_channelHistoryPersistentGeneration ==
	    g_channelJournalJobGeneration)
		g_channelHistoryPersistentDirty = false;
	g_channelJournalJobActive = false;
	g_channelJournalFreeSlot = rfChannelJournalFindFreeSlot();
}

static void rfChannelJournalStep(uint32_t now, uint8_t liveMask)
{
	if (!g_channelJournalJobActive || g_rfChHandoffState != RF_CH_IDLE ||
	    g_rfChGroupActive)
		return;
	const bool live = liveMask != 0u;
	if (live && (g_channelJournalLiveWriteUnsafe ||
		     g_channelJournalSoftDeviceEnabled))
		return;
	const uint32_t us = firmwareMicros();
	if (g_channelJournalLastWordUs &&
	    (uint32_t)(us - g_channelJournalLastWordUs) <
		    RF_CHANNEL_JOURNAL_WORD_INTERVAL_US)
		return;
	const uint8_t words = sizeof(RfChannelJournalRecord) / 4u;
	if (g_channelJournalJobWord >= words)
		return;
	const uint8_t word = g_channelJournalJobWord;
	// Commit is the last 32-bit word by construction. Sequential programming
	// therefore makes every partial/power-loss record invalid at boot.
	const uint32_t value = ((const uint32_t *)&g_channelJournalJob)[word];
	const uintptr_t address =
		rfChannelJournalSlotAddress((uint16_t)g_channelJournalJobSlot) +
		(uintptr_t)word * 4u;
	uint32_t durationUs = 0;
	bool durationValid = false;
	if (!rfChannelJournalProgramWord(address, value, &durationUs,
					 &durationValid)) {
		g_channelJournalJobActive = false;
		g_channelJournalFreeSlot = rfChannelJournalFindFreeSlot();
		return;
	}
	g_channelJournalLastWordUs = us;
	if (live && !durationValid)
		g_channelJournalLiveWriteUnsafe = true;
	else if (live && durationUs > RF_CHANNEL_JOURNAL_LIVE_WORD_MAX_US)
		g_channelJournalLiveWriteUnsafe = true;
	g_channelJournalJobWord++;
	if (g_channelJournalJobWord >= words)
		rfChannelJournalFinishWrite(now);
}

// Explicit Journal Builder actions may finish an already-started, pre-erased
// append record in one bounded gap: once at admission to clear a passive job
// that cannot advance live, and again for Builder's own final save. The passive
// path deliberately latches off after a slow live word; applying that latch here
// would deadlock a user-invoked Builder. No page erase is performed here.
static void rfChannelJournalDrainBuilderWrite(uint32_t now)
{
	if (!g_channelJournalJobActive || g_rfChHandoffState != RF_CH_IDLE ||
	    g_rfChGroupActive)
		return;
	const uint8_t words = sizeof(RfChannelJournalRecord) / 4u;
	while (g_channelJournalJobActive && g_channelJournalJobWord < words) {
		const uint8_t word = g_channelJournalJobWord;
		const uint32_t value =
			((const uint32_t *)&g_channelJournalJob)[word];
		const uintptr_t address =
			rfChannelJournalSlotAddress(
				(uint16_t)g_channelJournalJobSlot) +
			(uintptr_t)word * 4u;
		if (!rfChannelJournalProgramWord(address, value, nullptr,
						 nullptr)) {
			g_channelJournalJobActive = false;
			g_channelJournalFreeSlot =
				rfChannelJournalFindFreeSlot();
			return;
		}
		g_channelJournalJobWord++;
	}
	if (g_channelJournalJobActive && g_channelJournalJobWord >= words)
		rfChannelJournalFinishWrite(now);
}

static bool rfChannelJournalMaybeCollect(uint32_t now, uint8_t liveMask)
{
	if (g_channelJournalFreeSlot >= 0)
		return true;
	if (liveMask || g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive) {
		g_channelJournalNoLiveSinceMs = 0;
		return false;
	}
	if (!g_channelJournalNoLiveSinceMs) {
		g_channelJournalNoLiveSinceMs = now;
		return false;
	}
	if ((uint32_t)(now - g_channelJournalNoLiveSinceMs) <
	    RF_CHANNEL_JOURNAL_OFFLINE_GUARD_MS)
		return false;
	uint8_t keepPage = 0xFFu;
	if (g_channelJournalLatestSlot >= 0)
		keepPage = (uint8_t)g_channelJournalLatestSlot /
			   RF_CHANNEL_JOURNAL_RECORDS_PER_PAGE;
	const uint8_t erasePage = keepPage == 0u ? 1u : 0u;
	if (!rfChannelJournalErasePage(erasePage))
		return false;
	g_channelJournalFreeSlot = rfChannelJournalFindFreeSlot();
	g_channelJournalNoLiveSinceMs = now;
	return g_channelJournalFreeSlot >= 0;
}

static void rfChannelHistoryEnsureLoaded()
{
	rfChannelJournalLoad();
}

static void rfChannelHistorySyncResidence()
{
	if (g_channelHistoryResidenceChannel == g_sessCh)
		return;
	g_channelHistoryResidenceChannel = g_sessCh;
	g_channelHistoryResidenceOutcomeRecorded = false;
	const int idx = rfChannelHistoryPoolIndex(g_sessCh);
	if (idx >= 0) {
		// Good/bad streaks are consecutive-residence evidence. Never carry a
		// partial streak across a channel excursion and count it as continuous.
		g_channelHistoryRuntimeGoodStreak[idx] = 0;
		g_channelHistoryRuntimeBadStreak[idx] = 0;
	}
}

static void rfChannelHistoryRecordPersistentOutcome(uint8_t ch,
						    uint16_t worstPermille,
						    uint16_t meanPermille,
						    bool good)
{
	rfChannelHistoryEnsureLoaded();
	rfChannelHistorySyncResidence();
	if (g_channelHistoryResidenceOutcomeRecorded)
		return;
	const int idx = rfChannelHistoryPoolIndex(ch);
	if (idx < 0)
		return;
	g_channelHistoryResidenceOutcomeRecorded = true;
	const uint8_t worstPct =
		(uint8_t)(worstPermille > 1000u ? 100u : worstPermille / 10u);
	const uint8_t meanPct =
		(uint8_t)(meanPermille > 1000u ? 100u : meanPermille / 10u);
	if (!g_channelHistoryPersistentTrials[idx]) {
		g_channelHistoryPersistentWorstPct[idx] = worstPct;
		g_channelHistoryPersistentMeanPct[idx] = meanPct;
	} else if (good) {
		g_channelHistoryPersistentWorstPct[idx] =
			(uint8_t)(((uint16_t)g_channelHistoryPersistentWorstPct
						   [idx] *
					   3u +
				   worstPct) /
				  4u);
		g_channelHistoryPersistentMeanPct[idx] =
			(uint8_t)(((uint16_t)g_channelHistoryPersistentMeanPct
						   [idx] *
					   3u +
				   meanPct) /
				  4u);
	} else {
		// Bad current evidence must demote stale historical greatness quickly.
		g_channelHistoryPersistentWorstPct[idx] =
			(uint8_t)(((uint16_t)g_channelHistoryPersistentWorstPct
					   [idx] +
				   worstPct) /
				  2u);
		g_channelHistoryPersistentMeanPct[idx] =
			(uint8_t)(((uint16_t)
					   g_channelHistoryPersistentMeanPct[idx] +
				   meanPct) /
				  2u);
	}
	if (g_channelHistoryPersistentTrials[idx] != 0xFFu)
		g_channelHistoryPersistentTrials[idx]++;
	if (good) {
		if (g_channelHistoryPersistentConfidence[idx] < 15u)
			g_channelHistoryPersistentConfidence[idx]++;
		if (g_channelHistoryPersistentPenalty[idx])
			g_channelHistoryPersistentPenalty[idx]--;
	} else {
		if (g_channelHistoryPersistentConfidence[idx])
			g_channelHistoryPersistentConfidence[idx]--;
		if (g_channelHistoryPersistentPenalty[idx] < 10u)
			g_channelHistoryPersistentPenalty[idx] += 2u;
	}
	g_channelHistoryPersistentOrderCounter++;
	g_channelHistoryPersistentRecentOrder[idx] =
		g_channelHistoryPersistentOrderCounter;
	g_channelHistoryPersistentDirty = true;
	g_channelHistoryPersistentGeneration++;
}

static void rfChannelHistoryObserve(uint8_t ch, uint16_t worstPermille,
				    uint16_t meanPermille, bool valid)
{
	rfChannelHistoryEnsureLoaded();
	rfChannelHistorySyncResidence();
	const int idx = rfChannelHistoryPoolIndex(ch);
	if (idx < 0 || !valid)
		return;
	if (worstPermille >= RF_CHANNEL_HISTORY_GOOD_PERMILLE) {
		if (g_channelHistoryRuntimeGoodStreak[idx] != 0xFFu)
			g_channelHistoryRuntimeGoodStreak[idx]++;
		g_channelHistoryRuntimeBadStreak[idx] = 0;
		if (g_channelHistoryRuntimeGoodStreak[idx] >=
		    RF_CHANNEL_HISTORY_GOOD_WINDOWS) {
			rfChannelHistoryRecordPersistentOutcome(
				ch, worstPermille, meanPermille, true);
		}
	} else {
		g_channelHistoryRuntimeGoodStreak[idx] = 0;
		if (worstPermille < RF_CHANNEL_HISTORY_BAD_PERMILLE) {
			if (g_channelHistoryRuntimeBadStreak[idx] != 0xFFu)
				g_channelHistoryRuntimeBadStreak[idx]++;
			if (g_channelHistoryRuntimeBadStreak[idx] >=
			    RF_CHANNEL_HISTORY_BAD_WINDOWS)
				rfChannelHistoryRecordPersistentOutcome(
					ch, worstPermille, meanPermille, false);
		} else {
			g_channelHistoryRuntimeBadStreak[idx] = 0;
		}
	}
}

static void rfChannelHistoryMaybeCheckpoint(uint32_t now)
{
	rfChannelHistoryEnsureLoaded();
	const uint8_t liveMask = rfChannelLiveMask(now);
	if (!liveMask) {
		if (!g_channelJournalNoLiveSinceMs)
			g_channelJournalNoLiveSinceMs = now;
	} else {
		g_channelJournalNoLiveSinceMs = 0;
	}
	// An in-progress record is advanced in tiny, pre-erased word quanta. It is
	// paused across any channel handoff and automatically falls back to offline
	// completion if a live word ever exceeds the conservative stall budget.
	rfChannelJournalStep(now, liveMask);
	if (g_channelJournalJobActive || !g_channelHistoryPersistentDirty ||
	    g_channelHistoryPersistentWrites >=
		    RF_CHANNEL_HISTORY_PERSIST_MAX_WRITES_PER_BOOT ||
	    g_rfChHandoffState != RF_CH_IDLE || g_rfChGroupActive)
		return;
	if (g_channelHistoryPersistentLastWriteMs &&
	    (uint32_t)(now - g_channelHistoryPersistentLastWriteMs) <
		    RF_CHANNEL_HISTORY_PERSIST_MIN_INTERVAL_MS)
		return;
	// Once live word programming has failed the conservative stall budget,
	// do not create another passive job that cannot advance until the cohort
	// goes offline. Leaving such a job active would block the explicit Journal
	// Builder, which itself requires a live controller.
	if (liveMask && (g_channelJournalLiveWriteUnsafe ||
			 g_channelJournalSoftDeviceEnabled))
		return;
	if (g_channelJournalFreeSlot < 0 &&
	    !rfChannelJournalMaybeCollect(now, liveMask))
		return;
	if (!rfChannelJournalStartWrite())
		return;
	// Allow the first word immediately; later words are rate-shaped.
	rfChannelJournalStep(now, liveMask);
}
