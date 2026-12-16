# Link8 recovery experiment, 0.11.0-probe

## Purpose

Does the Steam Controller return fresh input on a second frequency during a fade? This diagnostic may perform worse if the controller stays home. No continuous hopping or forced channel migration is enabled by this change.

## What the public Valve update shows

Steam Mac manifest 1794536281, bins_hardware_all SHA-256 972b1c47706efcd9dc3bb668e9a17599d1b4300481e83697128defb97b0f5f54. PROTEUS_FW_6AC6869B and IBEX_FW_6AE90BC5 are the observed revisions. No Valve binaries are included. Addresses below refer to the Proteus application mapped at 0x8000 after its 32-byte header. They are approximate reference points for review of this revision.

- The input builder at 0x22c88 creates E3. The call at 0xa83e enters the exchange path shared with other messages. The short deadline at 0xa6da is 328 ticks at 32768 Hz, about 10 ms. Before expiry it uses the first channel. After expiry 0xa8b8 rotates through up to four entries, skipping 255. This depends on the populated map.
- A response on a nonprimary index or more than two set bits in the rolling 11-bit retry history can lead to the map update routine via 0xa98a or 0xaa32. This is not a simple three consecutive lost packets rule.
- At 0x1d23c the two branches construct an E4 message with a single chosen channel or the chosen channel followed by 2 and 80. The latter tries the old and proposed channels for about 10 ms and can extend to four entries for up to about 500 ms. The E4 builder is at 0x22ccc. The transmit routine sets the radio frequency from the selected entry. The 500 ms window concerns map negotiation, not a regular poll.
- The scorer at 0x964c considers even frequencies starting at 4. The separation helper at 0x93c8 assigns the maximum unsigned cost to 80 and the reference channel. Separation penalty falls to zero at 17 MHz. The other terms include packet error rate and two background measurements. This does not establish that 80 is never used.
- The controller's listening sequence, full conditions for enabling the three-entry map, and installed versions on the user's devices remain unknown. The OpenPuck observation of repeated E4 messages during setup does not measure in-game hopping speed.

## Test design

Use one active controller in Switch Pro + gyro, Normal, Auto channel. A manual lock disables the experiment. Only existing D retries after 12–299 ms without a reply are eligible. Handoff, peer service and scheduled peer probes are excluded. Eligible retries cycle home, 2, home, 80. When 80 is home, that arm counts as home. Primary polls, packet ID and relay frequency are preserved. Sessions, profiles and bonds keep their existing formats. The new optional telemetry field takes the space of one of eight recent detailed freeze rows. Total counts still include all freezes.

Compare the three Link8 rows. Valid means accepted status/input or an update. Fresh means the normal decoder advanced its input sequence. Each field stops accumulating when that row reaches 65,535 attempts. Older per-channel delivery and timeline data describe the logical home poll, including rescues. Use the new rows for physical retry results. A success shows the controller can answer on that frequency. Zero successes cannot rule out other timing, addresses or map setup. Deterministic ordering and differing fade duration preclude a causal performance estimate.

## Verification

Run make check and bash tests/check.sh. The peripheral simulation injects alternate responses during fades and checks retuning, sample accounting and normal cadence. The archive tests cover old and new records. No over-the-air performance claim is made.
