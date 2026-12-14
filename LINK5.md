# Link5 R1 • Cabinet test

This experimental build targets one active controller with multiple pairings saved. Keep your original dock port, board and seating position. Start with the Pro Micro. Use the board-specific instructions in START-HERE.txt.

## Set up once

1. Before flashing, copy the last saved Switch session and export your JSON backup. Leave the pairings and paddle settings alone. Save the JSON separately for each board.
2. After flashing, open OpenPuck-Link5.html in Chrome on your Mac, connect, and verify firmware 0.9.67-l5r1. Select Switch Pro + gyro, turn Remember last mode on and choose D under Connection quality → Switch Pro polling. Reconnect if the device restarts.
3. Click Cabinet Auto. Wait for confirmation, then check the preset name and all six switches. The build carries over the previous hitch-move setting, so selecting D alone can leave channel trials disabled. Keep standard recovery on. With one controller on, check that Current boot says input received on D. A prior saved session remains visible until you save another.
4. Turn off the controller. Unplug and reconnect the puck to check that the settings survived a power cycle. Check your profiles. If the link fails, reconnect on the Mac and select Retry + scan only or Link4 baseline. A remains a manual troubleshooting choice. D never switches itself to A.

## Play and save

Power the puck from the Switch dock with the cabinet as you normally use it. You can switch on the controller right away. Play for 15–20 minutes. Note any freezes you actually notice. Hold Steam + Y for two seconds to shut down, then leave the puck powered with all controllers off for ten seconds. Connect it to the Mac, open the included panel and click Last saved Switch session → Copy session. Save that text before another shutdown replaces it. The live graph on the Mac describes a different boot.

Check for D at 100%, Cabinet Auto, full startup sweeps, fresh reports, retries rescued, freeze clusters, worst gap, hardware faults, USB gaps, moves and returns. A healthy session can have zero moves. The chart samples radio energy near the puck. It cannot identify an interferer or measure conditions at the controller. Blank bars indicate insufficient recent data. A quieter reading alone cannot guarantee good delivery.

For a comparison, repeat with Retry + scan only, then repeat both in reverse order. Change only the preset, keep the same room and game, and power-cycle each run. Compare freezes and clusters per connected minute and actual interruptions. Each saved run is a single observation. There is no need to open the cabinet or relocate the dock for the first test.

## What Cabinet Auto does

- Startup scan attempts eight passes over fourteen channels before acquisition, with a 40 ms budget. Startup selection requires at least five complete passes. Background scans sample one channel at a time after a fresh reply when at least 2.5 ms of schedule margin remains. Three consecutive sampling failures suspend scanning until the next boot.
- Retry timing compares four extra delays (0, 160, 320 and 480 microseconds) on the existing same-ID retry. It learns from fresh replies, keeps sampling alternatives and resets its recent history on channel or active controller changes. The 4 ms schedule and one-second focus on the active controller remain.
- Measured channel changes require a candidate at least 6 MHz away and 6 dB quieter, using the second loudest of up to eight recent observations. No blind exploratory hop. During play the policy requires at least three loss-related stutters in its recent window, at least ten seconds on the channel and fresh neutral input for half a second. It permits up to three new trials per boot, with a 45-second cooldown. Standard loss recovery can still act independently.
- Rollback compares missed polls, stutters and freezes after a completed in-play change. After at least six seconds and 1,000 polls, a clearly worse result can trigger a return within the first minute if the previous channel is eligible and the controls are neutral. This cannot guarantee a return if the controller stops responding. Startup selection has no live comparison window.
- Channel memory uses the saved shutdown summary. A new preference needs a minute of play, at least 14,000 polls, about 2% loss or less, no freezes and at most two stutters. The preference belongs to the puck. The original RF journal remains separate.
- Retry + scan only disables Link5 channel moves, rollback and preference. Link4 baseline disables all six Link5 options while keeping D and its original staggered retries. For the exact prior firmware use Rollback. Copy your saved session first because Link4 cannot display the new format.

## Review

Source/Link5.patch applies to the Link4 PR #4 tree (a3e641c29f383efe46d2f84e3536dfd45e0cf3d9). Run git apply --check then git apply with the patch path from the repository root. Run bash tests/link5.sh and make check. The host tests use simulated radio registers and sample inputs. Neither board has been tested on physical hardware for this release.
