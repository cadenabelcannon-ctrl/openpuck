#pragma once

static void channelTask()
{
	const unsigned long now = millis();
	if (scoredStart(now))
		return;
	if ((uint32_t)(now - g_channelPolicyLastTickMs) < 100u)
		return;
	g_channelPolicyLastTickMs = now;
	linkStatsTick((uint32_t)now);
	if (!g_statsCh)
		g_statsCh = g_sessCh;

	const bool idle = g_rfChHandoffState == RF_CH_IDLE &&
			  !g_rfChGroupActive;
	if (g_channelPolicyPending && idle) {
		policy.settle(g_sessCh, now);
		// a move we asked for finished: landed on the target, or rolled back / aborted
		const uint8_t t = g_channelPolicyPending;
		g_channelPolicyPending = 0;

		linkStatsLogMove(g_channelPolicyFrom, t, LS_CAUSE_HITCH,
				 g_sessCh == t, (uint32_t)now);
		g_statsCh = g_sessCh;
	} else if (idle && g_sessCh != g_statsCh) {
		policy.settle(g_sessCh, now);
	}
	// any other settled change of channel (0.9.67 recovery, manual hop, journal builder)
	if (idle && g_sessCh != g_statsCh) {
		linkStatsLogMove(g_statsCh, g_sessCh, LS_CAUSE_OTHER, true,
				 (uint32_t)now);
		g_statsCh = g_sessCh;
	}
	const bool canAct = !adaptive::engine().hunt.active() &&
			    !g_channelLock && idle && !g_channelPolicyPending &&
			    g_qos && g_channelPolicyFeeding &&
			    !rfJournalBuilderActive() &&
			    !g_ambientSurveyManual && !g_ambientSurveyRunning;
	const bool smart = strictSwitchPolling();
	uint8_t mask = rfChannelLiveMask(now);
	bool group = mask & (mask - 1);
	uint8_t t = smart && canAct &&
				    (group || policy.trial ||
				     !(policy.flags & spectrum::Moves) ||
				     !(policy.flags & (spectrum::Startup |
						       spectrum::Background)) ||
				     !adaptive::primary(g_sessCh)) ?
			    policyTarget(now) :
			    0;
	if (t && canAct && t != g_sessCh) {
		const uint8_t from = g_sessCh;
		rfHopTo(t);
		if (g_rfChGroupActive) {
			if (smart)
				policy.request(t, now);
			g_channelPolicyPending = t;
			g_channelPolicyFrom = from;
		} else if (g_sessCh != from) {
			// moved without a group handoff (nothing to coordinate): it's ours, log it as such
			linkStatsLogMove(from, g_sessCh, LS_CAUSE_HITCH, true,
					 (uint32_t)now);
			g_statsCh = g_sessCh;
		}
	}
}

void rfHitchPolicyState(LinkStatsPolicy *out)
{
	out->channel = g_sessCh;
	out->flags =
		(uint8_t)(LSP_INDEPENDENT_D | LSP_LINK4 | LSP_LINK5 |
			  (g_channelPolicyFeeding ? LSP_JUDGING : 0) |

			  (g_channelPolicyPending ? LSP_PENDING : 0) |
			  (!g_channelLock && g_qos ? LSP_AUTO : 0) |
			  (cfgExtRead(CFG_EXT_HITCH_MOVES) != 0 ? LSP_ADAPTIVE :
								  0));
	out->engine = pollEngineStatus() | 0x80u;
	out->futile = policy.failures;
	const uint32_t r = policy.recent.sum().stutters;
	out->recentHitches = r > 0xFF ? 0xFF : (uint8_t)r;
}
