# OpenPuck Link4 R1

Experimental Switch Pro build 0.9.67-l4r1. Use one active controller. Keep the same dock, cabinet door position, couch and game as the previous test. The goal is fewer noticeable freezes. The firmware cannot increase antenna gain or guarantee reception.

## Before the first test

In Chrome, connect with your existing configurator. Use Copy session for the previous run and Backup & clone → Export to file… for the settings and pairings. Keep the JSON private. No factory erase or new pairing is part of this test.

Follow the included board instructions. Open OpenPuck-Link4.html locally in Chrome, connect and verify 0.9.67-l4r1, Switch Pro + gyro, Remember last mode on and D · Link4 adaptive retries. Verify the paddles, then turn on the controller. Look for “last input on D”. If needed, restart the controller with LB + A + Steam for its second receiver slot. If D reports a hardware fault, stop the test and copy the message. No automatic fallback to A exists. You can select A manually in the Mac configurator.

## Cabinet test

1. Start with Hitch-driven channel moves off. This keeps normal recovery and isolates Link4 timing from the optional channel experiment. Move the puck to the Switch and play for 15–20 minutes. Note noticeable episodes before reading the numbers.
2. Hold Steam + Y for two seconds to shut down. Keep the puck powered for ten seconds with all controllers off. On the Mac, use Last saved Switch session → Copy session and save that text before the next test. Verify recorded polls D 100%.
3. If stutters persist, repeat with Hitch-driven channel moves on. Briefly release the controls during a natural break after a bad stretch. The existing neutral-input, signal, cooldown and handoff checks still apply. A session with zero channel changes cannot show whether another channel would help.
4. Alternate the order in another pair of sessions. Compare freeze episodes per minute, longest stutter, gaps of at least 2.5 seconds and how the game felt. For the first run, compare against Link3's 31 individual freezes in about 12 minutes. Link3 did not count episodes.

## What changed

- Main D polls remain scheduled every 4 ms. On a missed primary poll within 300 ms of a live reply, one same-ID retry can shift by 0, 160, 320 or 480 microseconds if there is room. Otherwise it uses the original immediate retry when possible.
- During unannounced fades, D keeps prioritizing that controller for one second instead of 300 ms. This can delay finding another controller by up to roughly 700 ms. The input-release timeout is unchanged. Advertising is paced during that extra interval.
- With hitch moves enabled, D prefers channels rated good by the journal. If no eligible good alternative exists and at least three missed-reply stutters occurred in 20 seconds, it may try one untested channel per boot, more than 10 MHz away. It prefers lower ambient energy when survey data exists and greater separation on ties. The existing journal and normal recovery remain in place. There is no new continuous spectrum scan or guaranteed persistence of a trial channel.
- Saved sessions group 100 ms to under 2.5 s freezes separated by less than two seconds into episodes. Larger gaps are reported separately. Signal includes only smoothed readings on fresh replies. A timeout cannot tell which direction of the wireless exchange failed. Channel rows cover the first five distinct channels during active D sampling. New sessions need the Link4 page. Older versions can ignore the new summary.

## Verification

The register simulation and host tests cover time wrap, multiple pairings, retries, fades, channel filtering, episode grouping and report parsing. Real Switch and cabinet testing is still needed. The included source patch applies to Link3 R3 commit 6bb31f3. Run tests/link3.sh with bash, then node tests/link4_panel.js and make check.
