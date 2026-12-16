#pragma once

static uint8_t rfAmbientMeasureChannel(uint8_t ch, uint16_t sampleUs)
{
	const uint8_t restoreCh = rfChannelLiveMask(millis()) ? g_sessCh :
								g_rfCh;
	rfConfig(ch);
	NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;
	NRF_RADIO->EVENTS_READY = 0;
	NRF_RADIO->EVENTS_RSSIEND = 0;
	NRF_RADIO->TASKS_RXEN = 1;
	const uint32_t readyUs = firmwareMicros();
	while (!NRF_RADIO->EVENTS_READY &&
	       (uint32_t)(firmwareMicros() - readyUs) < 1000u) {
	}
	if (!NRF_RADIO->EVENTS_READY) {
		NRF_RADIO->TASKS_DISABLE = 1;
		RWAIT_DISABLED();
		NRF_RADIO->EVENTS_DISABLED = 0;
		NRF_RADIO->SHORTS = 0;
		rfConfig(restoreCh);
		return 0;
	}

	uint8_t strongest = 0;
	const uint32_t startUs = firmwareMicros();
	do {
		NRF_RADIO->EVENTS_RSSIEND = 0;
		NRF_RADIO->TASKS_RSSISTART = 1;
		const uint32_t sampleStartUs = firmwareMicros();
		while (!NRF_RADIO->EVENTS_RSSIEND &&
		       (uint32_t)(firmwareMicros() - sampleStartUs) < 200u) {
		}
		if (NRF_RADIO->EVENTS_RSSIEND) {
			const uint8_t sample =
				(uint8_t)(NRF_RADIO->RSSISAMPLE & 0x7Fu);
			if (sample && (!strongest || sample < strongest))
				strongest = sample;
		}
		delayMicroseconds(80);
	} while ((uint32_t)(firmwareMicros() - startUs) < sampleUs);

	NRF_RADIO->TASKS_DISABLE = 1;
	RWAIT_DISABLED();
	NRF_RADIO->EVENTS_DISABLED = 0;
	NRF_RADIO->SHORTS = 0;
	rfConfig(restoreCh);
	return strongest;
}

bool rfRecoveryRequestAmbientSurvey()
{
	if (rfJournalBuilderActive())
		return false;
	// Re-clicking an already accepted explicit survey is idempotent. If the
	// radio is instead running an autonomous scan, explicit user intent wins:
	// discard that partial scan and restart from the first pool channel.
	if (g_ambientSurveyManual &&
	    (g_ambientSurveyRunning || g_ambientSurveyPending))
		return true;
	if (g_ambientSurveyRunning)
		rfAmbientSurveyAbort();
	g_ambientSurveyFailure = RF_AMBIENT_SURVEY_FAIL_NONE;
	g_ambientSurveyFailureChannel = 0;
	g_ambientSurveySampleRetry = 0;
	g_ambientSurveyManual = true;
	g_ambientSurveyPending = true;
	return true;
}

static void rfJournalBuilderRequestAmbientSurvey()
{
	if (g_ambientSurveyRunning)
		rfAmbientSurveyAbort();
	g_ambientSurveyFailure = RF_AMBIENT_SURVEY_FAIL_NONE;
	g_ambientSurveyFailureChannel = 0;
	g_ambientSurveySampleRetry = 0;
	g_ambientSurveyManual = true;
	g_ambientSurveyPending = true;
}

static void rfAmbientSurveyAbort()
{
	g_ambientSurveyRunning = false;
	g_ambientSurveyIndex = 0;
	g_ambientSurveyPass = 0;
	g_ambientSurveyChannel = 0;
	g_ambientSurveySampleRetry = 0;
	memset(g_ambientWorkRssi, 0, sizeof g_ambientWorkRssi);
	memset(g_ambientWorkSamples, 0, sizeof g_ambientWorkSamples);
}

static void rfAmbientSurveyBegin(unsigned long now)
{
	memset(g_ambientWorkRssi, 0, sizeof g_ambientWorkRssi);
	memset(g_ambientWorkSamples, 0, sizeof g_ambientWorkSamples);
	g_ambientSurveyIndex = 0;
	g_ambientSurveyPass = 0;
	g_ambientSurveyChannel = g_recoveryChannelPool[0];
	g_ambientSurveySampleRetry = 0;
	g_ambientSurveyLastStepMs = now - RF_AMBIENT_SURVEY_STEP_MS;
	g_ambientSurveyRunning = true;
	g_ambientSurveyPending = false;
}

static bool rfAmbientSurveyComplete()
{
	for (uint8_t i = 0; i < RF_CHANNEL_HISTORY_POOL_COUNT; i++)
		if (!g_ambientWorkSamples[i])
			return false;
	return true;
}

static void rfAmbientSurveyTask()
{
	const unsigned long now = millis();
	const bool live = rfChannelLiveMask(now) != 0u;
	const bool handoff = g_rfChHandoffState != RF_CH_IDLE ||
			     g_rfChGroupActive;
	if (handoff) {
		g_ambientSurveyIdleSinceMs = 0;
		if (g_ambientSurveyRunning) {
			rfAmbientSurveyAbort();
			if (g_ambientSurveyManual)
				g_ambientSurveyPending = true;
		}
		return;
	}
	// Automatic ambient scanning must not compete with post-hop reacquisition.
	// Explicit Survey and Builder surveys set g_ambientSurveyManual and bypass
	// this grace deliberately. The existing idle guard starts only afterward.
	if (!g_ambientSurveyManual && g_qosLastHopMs &&
	    (uint32_t)(now - g_qosLastHopMs) <
		    RF_AMBIENT_SURVEY_POST_HOP_GUARD_MS) {
		g_ambientSurveyIdleSinceMs = 0;
		if (g_ambientSurveyRunning)
			rfAmbientSurveyAbort();
		return;
	}
	if (live && !g_ambientSurveyManual) {
		g_ambientSurveyIdleSinceMs = 0;
		if (g_ambientSurveyRunning)
			rfAmbientSurveyAbort();
		return;
	}
	if (!g_ambientSurveyManual) {
		if (!g_ambientSurveyIdleSinceMs)
			g_ambientSurveyIdleSinceMs = now;
		if ((uint32_t)(now - g_ambientSurveyIdleSinceMs) <
		    RF_AMBIENT_SURVEY_IDLE_GUARD_MS)
			return;
	} else {
		g_ambientSurveyIdleSinceMs = 0;
	}

	// Rate-limit autonomous retries after either a success or a failed
	// attempt. Explicit/Builder requests set pending and bypass this freshness
	// gate, so a user-requested retry always starts immediately.
	const unsigned long lastAttempt =
		g_ambientSurveyLastAttemptMs > g_ambientSurveyLastCompleteMs ?
			g_ambientSurveyLastAttemptMs :
			g_ambientSurveyLastCompleteMs;
	const bool stale = !lastAttempt || (uint32_t)(now - lastAttempt) >=
						   RF_AMBIENT_SURVEY_REFRESH_MS;
	if (!g_ambientSurveyRunning) {
		if (!g_ambientSurveyPending && !stale)
			return;
		rfAmbientSurveyBegin(now);
	}
	if ((uint32_t)(now - g_ambientSurveyLastStepMs) <
	    RF_AMBIENT_SURVEY_STEP_MS)
		return;
	g_ambientSurveyLastStepMs = now;

	const uint8_t i = g_ambientSurveyIndex;
	g_ambientSurveyChannel = g_recoveryChannelPool[i];
	const uint8_t sample = rfAmbientMeasureChannel(
		g_ambientSurveyChannel, RF_AMBIENT_SURVEY_SAMPLE_US);
	if (!sample) {
		if (g_ambientSurveySampleRetry <
		    RF_AMBIENT_SURVEY_SAMPLE_RETRY_MAX) {
			g_ambientSurveySampleRetry++;
			return;
		}
		const bool reportFailure = g_ambientSurveyManual;
		g_ambientSurveyFailure =
			reportFailure ? RF_AMBIENT_SURVEY_FAIL_SAMPLE_TIMEOUT :
					RF_AMBIENT_SURVEY_FAIL_NONE;
		g_ambientSurveyFailureChannel =
			reportFailure ? g_ambientSurveyChannel : 0u;
		g_ambientSurveyLastAttemptMs = now;
		rfAmbientSurveyAbort();
		g_ambientSurveyPending = false;
		g_ambientSurveyManual = false;
		return;
	}
	g_ambientSurveySampleRetry = 0;
	if (!g_ambientWorkRssi[i] || sample < g_ambientWorkRssi[i])
		g_ambientWorkRssi[i] = sample;
	if (g_ambientWorkSamples[i] != 0xFFu)
		g_ambientWorkSamples[i]++;
	if (++g_ambientSurveyIndex >= RF_CHANNEL_HISTORY_POOL_COUNT) {
		g_ambientSurveyIndex = 0;
		g_ambientSurveyPass++;
	}
	if (g_ambientSurveyPass < RF_AMBIENT_SURVEY_PASSES)
		return;

	if (!rfAmbientSurveyComplete()) {
		uint8_t failedChannel = 0;
		for (uint8_t j = 0; j < RF_CHANNEL_HISTORY_POOL_COUNT; j++)
			if (!g_ambientWorkSamples[j]) {
				failedChannel = g_recoveryChannelPool[j];
				break;
			}
		const bool reportFailure = g_ambientSurveyManual;
		g_ambientSurveyFailure =
			reportFailure ? RF_AMBIENT_SURVEY_FAIL_INCOMPLETE :
					RF_AMBIENT_SURVEY_FAIL_NONE;
		g_ambientSurveyFailureChannel = reportFailure ? failedChannel :
								0u;
		g_ambientSurveyLastAttemptMs = now;
		rfAmbientSurveyAbort();
		g_ambientSurveyPending = false;
		g_ambientSurveyManual = false;
		return;
	}
	memcpy(g_ambientStableRssi, g_ambientWorkRssi,
	       sizeof g_ambientStableRssi);
	g_ambientStableValid = true;
	g_ambientSurveyGeneration++;
	g_ambientSurveyLastCompleteMs = now;
	g_ambientSurveyLastAttemptMs = now;
	g_ambientSurveyFailure = RF_AMBIENT_SURVEY_FAIL_NONE;
	g_ambientSurveyFailureChannel = 0;
	rfAmbientSurveyAbort();
	g_ambientSurveyPending = false;
	g_ambientSurveyManual = false;
}
