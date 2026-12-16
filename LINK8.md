# Link8 recovery experiment, 0.11.3

## Purpose

Test whether changing the primary channel after a burst of retries or a backup reply reduces freezes. This is an independent implementation based on static firmware analysis. It can interrupt input and has not been validated on physical hardware. Use one active controller, Normal and Auto. Export settings first. A manual channel lock disables autonomous moves and alternate retries.

## Scoring and migration in 0.11.3

Proteus 0x9248 and 0x9990 sample even channels 4 through 80. The scan takes the strongest of ten RSSI magnitudes, tracks a Q16 average with 1/64 update weight, and tracks a peak that responds immediately to louder readings and otherwise decays. The startup data copy at 0xf048 and zero initialization at 0xf030 indicate default weights of 1000 for separation, 1000 for packet errors, 500 for average noise and zero for the separate peak term. Runtime overrides remain possible.

At 0x964c and 0x93c8 the candidate cost is reproduced here as follows.

- Exclude 80 and the current primary. The highest even channel wins a tie. At startup omit the separation penalty.
- Charge 1000 per MHz short of 17 MHz separation and 1000 per whole percentage point of packet errors.
- Add 500 times the integer part of the noise difference raised to 1.5, capped at a difference of 109 dB. The reference is the quietest tracked average. Tests check all 110 curve entries.

The three-entry branch near 0x1d2da and the retry history near 0xa70a and 0xa9e4 inform the migration sequence. During single-controller D play with measured moves enabled, an accepted backup response or a successful exchange with at least three retried polls in the last eleven can request a scored E4 without waiting for centered controls. For 10 ms alternate transmissions between the existing and proposed primaries, then include 2 and 80 for up to 500 ms more. Send the new primary followed by 2 and 80. Require a matching acknowledgment, then verify a fresh report on the proposed primary within 100 ms. Otherwise attempt a reverse map using the same bounded schedule. If both directions fail the puck resumes on the old primary. A missed reverse acknowledgment leaves controller state uncertain.

### OpenPuck-specific choices

- The controller and puck builds and runtime options in the room are unknown. OpenPuck keeps 4 ms primary polling and prioritizes rumble over map commands. A scheduled command can be deferred. Normal alternate retries pause during map transmission. Multiple active controllers use the existing coordinated handoff.
- Startup aims for three passes with up to ten readings per visit. Background scanning takes one reading per available slot. Only measured alternatives qualify. This differs from the nominal Proteus survey timer. The charts and persistent journal retain the original 14 channels. The 39-channel table is volatile.
- The error estimator uses active home attempts including misses preceding retries, discounts history at 1024 attempts and starts unseen loss at zero. Exact Valve counter lifetimes and runtime overrides are uncertain. A failed destination is excluded until another move finishes. A five-second cooldown limits repeated negotiations. Verification and rollback timing are local safeguards.
- The saved Link8 migrations rows count trigger causes, commands in both directions, forward acknowledgments, verified changes, reverse attempts and acknowledgments, and interruptions. Compare freezes per connected minute, longest gap and reversals against the previous run under the same conditions. An ACK alone is insufficient.


## What the public Valve update shows

Steam Mac manifest 1794536281, bins_hardware_all SHA-256 972b1c47706efcd9dc3bb668e9a17599d1b4300481e83697128defb97b0f5f54. PROTEUS_FW_6AC6869B and IBEX_FW_6AE90BC5 are the observed revisions. No Valve binaries are included. Addresses below refer to the Proteus application mapped at 0x8000 after its 32-byte header. They are approximate reference points for review of this revision.

- The input builder at 0x22c88 creates E3. The call at 0xa83e enters the exchange path shared with other messages. The short deadline at 0xa6da is 328 ticks at 32768 Hz, about 10 ms. Before expiry it uses the first channel. After expiry 0xa8b8 rotates through up to four entries, skipping 255. This depends on the populated map.
- A response on a nonprimary index or more than two set bits in the rolling 11-bit retry history can lead to the map update routine via 0xa98a or 0xaa32. This is not a simple three consecutive lost packets rule.
- At 0x1d23c the two branches construct an E4 message with a single chosen channel or the chosen channel followed by 2 and 80. The latter tries the old and proposed channels for about 10 ms and can extend to four entries for up to about 500 ms. The E4 builder is at 0x22ccc. The transmit routine sets the radio frequency from the selected entry. The 500 ms window concerns map negotiation, not a regular poll.
- The scorer at 0x964c considers even frequencies starting at 4. The separation helper at 0x93c8 assigns the maximum unsigned cost to 80 and the reference channel. Separation penalty falls to zero at 17 MHz. The other terms include packet error rate and two background measurements. This does not establish that 80 is never used.
- The full conditions for enabling the three-entry map, and installed versions on the user's devices remain unknown. The OpenPuck observation of repeated E4 messages during setup does not measure in-game hopping speed.

## Controller findings

IBEX_FW_6AE90BC5 uses the same application mapping. At 0x18040 the dispatch table subtracts E2. Entry 2 leads to 0x180cc for E4. The handler fills a four-byte map with FF, then copies up to four payload bytes before comparing the primary with the current channel. A same-primary map therefore still updates the other entries. A matching RF reply is evidence of delivery, not proof the application completed the copy.

At 0x17f88 the code sets a 16384-tick deadline and selects the first entry. A message wait at 0x17fbe uses 328 ticks. On timeout the index advances modulo four at 0x17ff8, skipping FF. Each populated entry gets a wait of 426 ticks at 0x1802a. At 32768 ticks per second these are about 500, 10 and 13 ms. The deadline is checked between waits. These are nominal queue waits, not measured RF dwell times. A received message can end the search early. Neither observations nor this build establish exact equivalence to Valve's scheduling.

## What follows a successful backup poll

I rechecked the exact application payloads in the package above. SHA-256 of the full firmware files including headers follows.

- Ibex bc590009cb3dfa646073581aa4f9484af68f47313deb56c77ef9f064deec3a4d
- Proteus bc743790b60050354c01080107068bf33516d03830b406cfc9fd5179570ff596

**Controller.** The E3 dispatch at 0x1804a leads to 0x18122. For a bare input request, 0x18142 takes the common completion path at 0x18090. At 0x180c8 the current channel is retained for the next comparison. Execution loops to 0x17f24. At 0x17f98 the first map entry is read again and compared to the previous channel. If different, the radio is stopped, retuned at 0x17fb0 and restarted before the 328-tick wait. The next search initializes its index to zero at 0x17fce. A successful backup E3 does not by itself promote that channel.

**Puck.** At 0xa8b8 the map index advances. A successful positive index sets a flag at 0xa72c. If that flag reaches 0xa942, the path can request a new map at 0xa98a. Both branches at 0x1d268 and 0x1d2da call the scorer. In the latter, the scorer result goes first, 2 and 80 go second and third. The candidate range starts at 4 and 80 receives maximum cost. A scored primary change is distinct from promoting the frequency that just answered. Version 0.11.3 implements scored primary changes.

**Timing limit.** The 328 and 426 waits use the queue function at 0x3fc78. The conversion at 0x2073a–0x2075c independently supports a 32768 Hz clock. Three waits total 1278 ticks, about 39.002 ms. Each retune adds work outside the wait. Also, the controller can hear a request whose response the puck misses. The two ends then have different timing references. Crystal drift alone cannot measure that error.

## Test design

Use one active controller in Switch Pro + gyro, Normal, Auto channel. A manual lock disables the experiment. In Switch Pro D Auto, startup remaps a stored 2 or 80 to 74 and automatic choices exclude both backup frequencies. The fallback choice of 74 is experimental. After an active reply the scheduler can send E4 with the same home, 2 and 80 in spare time. It tries at most three times per connection or primary change with at least 40 ms between tries. A return after 500 ms without a response rearms setup. The response check requires CRC, matching low tag bits and empty, F1 or F3 payload. An empty reply alone does not demonstrate fresh input.

Only retries after a matching response count. The scheduler estimates the next launch against the last accepted radio completion using a wrapping microsecond clock. From 12 ms through just under 500 ms, it projects the repeating channel 2, channel 80, home pattern from the tick counts. A guard of about 1 ms near alternate window edges keeps uncertain retries on home. After 500 ms existing recovery can still use home. A backup success can now initiate a separate scored migration.

Use the included HTML. The new telemetry tag keeps five recent detailed D freezes in the fixed-size record. All freezes count toward totals. Each retry row includes the subset at least 49 ms into the gap. After fresh input on a retry it also counts whether the next primary poll on the same home channel delivered fresh input, excluding follow-ups more than 8 ms later. That is an indirect check of recovery and cannot establish the controller's exact tuning state.

Check the E4 setup counts first. Without a matching reply no probe results are expected. Compare the three Link8 rows. Valid means accepted status/input or an update. Fresh means the normal decoder advanced its input sequence. Each field stops accumulating when that row reaches 65,535 attempts. Older per-channel delivery and timeline data describe the logical home poll, including rescues. Use the new rows for physical retry results. A success shows the controller can answer on that frequency. Zero successes cannot rule out other timing, addresses or map setup. Deterministic ordering and differing fade duration preclude a causal performance estimate.

## Verification

Run make check and bash tests/check.sh. The peripheral simulation injects alternate responses during fades and checks retuning, sample accounting and normal cadence. The archive tests cover old and new records. No over-the-air performance claim is made.
