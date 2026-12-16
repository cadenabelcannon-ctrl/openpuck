# Link9 0.12.0 • Experimental Switch Pro recovery

Use the matching panel, Normal, Auto and one active controller. Export a backup before flashing. The Link8 folder under Rollback contains the previous application and panel. Settings, bindings, flash layout and paddle formats are unchanged. No physical performance has been measured.

## What the two firmware images show

I used the public Steam hardware package and the Proteus and Ibex application revisions identified in LINK8.md. The package SHA-256 matched. These are static observations about specific builds. No Valve binaries or disassembly are included.

* Proteus 0xa6c0–0xa706 establishes an overall 16,384-tick deadline and a 328-tick short deadline. At 0xa880–0xa8f0 the short path uses entry zero. The extended path advances the index modulo four and skips empty entries. With a confirmed three-entry map this gives 2, 80, primary, repeating. The 500 ms deadline also applies here, revising the narrower reading in the original Link8 notes.
* Around 0xa7d0–0xa7f4 the failed exchange path calls the replacement estimator with zero successes and ten failures for the primary. The helper at 0x1d358 replaces counters. The separate helper at 0x1d38c accumulates them. OpenPuck applies the loss penalty once on expiry of an eligible search. Its rolling history remains an approximation.
* At 0x1d31a and 0x1d298 the narrow and extended E4 passes call the same iterator separately. At 0x1d1ec the iterator starts at zero. The new pass therefore begins with the old primary again. At 0x1d29c–0x1d2d0 the local map update is conditional. The caller takes an error path after a failed negotiation. I could not establish an exact Valve reverse-timeout algorithm.
* Proteus initializes a map-mode byte to zero near 0xad00 and can set it from a received field at 0xa52a–0xa560. OpenPuck still requires an acknowledged setup map for ordinary rotation. The firmware revisions and active mode of a particular retail pair are unknown.
* Proteus builds an E3 and appends queued records at 0xa83e–0xa87e using 0x22ca4. Ibex walks records after E3 at 0x18122 and dispatches type 5 at 0x18210. OpenPuck can put one eligible amplitude update in the input request. It keeps identical bytes on the immediate retry. Setup, queries, stop bursts and other commands stay on the separate path.

## Local engineering choices

For the solo D path we rotate actual eligible attempts including first polls and retries from approximately 10.01 ms after the first missed launch until 500 ms. The 4 ms frame, immediate retry budget, USB queue, per-frame packet IDs, map setup and emergency recovery remain OpenPuck's. After expiry the puck resumes ordinary home polling. A manual lock disables alternate channels. Multiple live controllers use coordinated handoffs.

Following a reverse timeout or reverse ACK the receiver resumes the previous primary and interleaves the proposed primary, 2, proposed primary and 80 on eligible retries. Confirmation of a reversal is not proof that the controller has already retuned. Only fresh decoded input on one of the two primaries resolves the ambiguity. Backup replies can carry input but cannot select the primary. The search releases the handoff reservation immediately. It continues with no separate five-second wait until resolved or invalidated by another live controller, a settings or mode change, controller shutdown or a conflicting radio operation. A controller that never responds can remain unresolved. Separate relays are deferred for the searching slot during reconciliation.

## How to evaluate

Save with Steam + Y, leave powered for at least five seconds and use Copy session on Latest. Confirm duration, D share and the new Link9 lines. Compare freezes per connected minute, worst freeze and actual play feel with Link8 under similar conditions. Rotation rows now include initial polls and retries. The 49 ms subset is timed from the last accepted response. The 500 ms expiration counter refers to ordinary rotation. Reconciliation shows searches, retry probes and which primary returned. Combined rumble counts transmissions, not confirmed playback. The existing fixed archive retains four detailed freezes plus totals and new counters. The panel still reads earlier archives.

Run make check and bash tests/check.sh. Tests cover simulated timer wrapping, slot isolation, incorrect-channel responses, a lost reverse ACK, hardware register replay with a reply on channel 8, payload retention on retry, and older panel versions. The 6,786-case synthetic sweep assumes attempts every 2 ms, a continuously blocked home channel and perfect backup delivery after the fade. It tests phase coverage only. Real interference can cover all channels, device timing can vary and hardware tests are still required.
