# Link8 recovery experiment, 0.11.1-probe

## Purpose

Does the Steam Controller return fresh input on a second frequency during a fade? This diagnostic may perform worse if the controller stays home. No continuous hopping or forced channel migration is enabled by this change.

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

## Test design

Use one active controller in Switch Pro + gyro, Normal, Auto channel. A manual lock disables the experiment. In Switch Pro D Auto, startup remaps a stored 2 or 80 to 74 and automatic choices exclude both backup frequencies. The fallback choice of 74 is experimental. After an active reply the scheduler can send E4 with the same home, 2 and 80 in spare time. It tries at most three times per connection or primary change with at least 40 ms between tries. A return after 500 ms without a response rearms setup. The response check requires CRC, matching low tag bits and empty, F1 or F3 payload. An empty reply alone does not demonstrate fresh input.

Only retries after a matching response count. Age is measured since the last received reply. During 12–20 ms retries target 2, during 24–33 ms they target 80, and in the gaps before 49 ms retries stay home. Later retries alternate home, 2, home, 80 through 999 ms. Existing half-rate extended retry scheduling after 300 ms is preserved. The firmware keeps E3 primary polls on the home frequency and excludes active handoffs and peer service. Sessions, profiles and bonds keep their existing formats. The new optional telemetry field takes the space of one of eight recent detailed freeze rows. Total counts still include all freezes.

Check the E4 setup counts first. Without a matching reply no probe results are expected. Compare the three Link8 rows. Valid means accepted status/input or an update. Fresh means the normal decoder advanced its input sequence. Each field stops accumulating when that row reaches 65,535 attempts. Older per-channel delivery and timeline data describe the logical home poll, including rescues. Use the new rows for physical retry results. A success shows the controller can answer on that frequency. Zero successes cannot rule out other timing, addresses or map setup. Deterministic ordering and differing fade duration preclude a causal performance estimate.

## Verification

Run make check and bash tests/check.sh. The peripheral simulation injects alternate responses during fades and checks retuning, sample accounting and normal cadence. The archive tests cover old and new records. No over-the-air performance claim is made.
