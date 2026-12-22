# Switch radio investigation • Link10 to Link13

**Link10 result.** The Ibex controller has a long channel 2 discovery state after losing its private channel map. A 50 ms queue timeout inside that state can easily be mistaken for a listening window. Link10 keeps the existing beacon intervals but gives the correct bond priority when discovery is due. It also matches the Proteus 2 Mbit preamble in D and corrects protocol diagnostics.

Verified means a static path in these images or the named OpenPuck source. Inferred means an interpretation requiring a trace. Unresolved means no conclusion. No over-the-air measurement has been made. Addresses are Thumb instruction addresses with the application mapped at 0x8000 after the 32-byte wrapper. See LINK8.md for package provenance. No vendor code is included.

| Input | SHA-256 |
|---|---|
| Steam hardware package, manifest 1794536281 | 972b1c47706efcd9dc3bb668e9a17599d1b4300481e83697128defb97b0f5f54 |
| Ibex 6AE90BC5 application after wrapper | a683dc47a1bd1a7231e425044ef004b5137ccd25bfd67f851905471a0289d14b |
| Proteus 6AC6869B application after wrapper | ee8e23acf14e8280edc4b94cb83cb9a7151e5ed8828000d98cd353b9f8cb747e |

## 1. Quality reporting

**Verified.** Proteus dispatches F3 at 0xa2cc–0xa2ea and 0xa52a–0xa560. The byte after F3 selects protocol version 0 or 1 at slot offset 2029. See initialization at 0xad00 and map selection at 0x1d250. OpenPuck used buffer offset 6 even for short reports. Link10 reads offset 3 after checking length and logs v0, v1 and unknown separately. It leaves negotiation unchanged. Expect repeated F3 on a fixed version to give a stable value even when reception fluctuates.

**Verified.** Proteus accumulates quality locally at 0xa746–0xa7b6 using radio metadata, successes, failed primary attempts and largest intersuccess interval. 0x9f48 and 0xa018–0xa12e construct a 13-byte 0x7b record with four little-endian 16-bit fields (elapsed ms, successes, primary failures, maximum spacing ms), a signal byte, reason and two map entries. The periodic path checks the configured interval at 0xaa4e–0xaa82. The reset path at 0xb69e–0xb6ce sets 500 ms and disables debug. 0xb7f0 permits override. Reasons include periodic (0), retry burst (1), nonprimary success (2) and expiry (3). Expect event reports before the periodic deadline if enabled during a burst.

**Inferred.** Signal appears to be an RSSI estimate and dispatch through 0x1d462 looks host-facing. Check the receiver's USB trace for 0x7b with the same intervals. **Unresolved.** No separate Ibex quality warning, cadence or causal move trigger was established. A repeatable field changing ahead of receiver-side loss under one-way attenuation would challenge the local-only explanation. No anticipatory move added.

## 2. After the search expires

**Verified.** Ibex checks the 16,384-tick deadline between waits (0x17f88–0x17ff6). Loss selects state 3 unless the stop path at 0x17f64 clears it. The 0x18636 caller returns to dispatch at 0x182c6. The transition can overshoot 500 ms. This clock starts on the controller and is distinct from our last received reply.

* State 3 clears queues at 0x183c6. At 0x18436–0x18456 it sets the shared ibex address and prefix 0x10, tunes channel 2 once, starts RX and arms 1,966,080 ticks (60 seconds at 32,768 Hz).
* 0x1845e–0x1847c waits on events. 0x185dc–0x18622 gives a queue read 1,639 ticks (50.02 ms). An empty read, wrong length, wrong type or either wrong ID loops to the event wait without retuning. There is no periodic 50 ms radio restart or alternating channel in this loop. Timeout, disable and bond update take separate exits. Bond update can restart discovery.
* A matching 18-byte E1 with both four-byte IDs selects state 4. 0x184ac–0x18510 installs the advertised channel, base and prefix. Proteus builds E1 at 0x22c2e and sends on 2 at 0xac28–0xac36, waits 33 ticks (about 1 ms), then tries E2 on the session channel at 0xac4a–0xac5a. The outer loop waits for events at 0xabb2, with a 250-attempt counter and timer adjustment at 0xac66–0xac84.

**Inferred.** The receiver stays available across the long state. **Unresolved.** Interrupt-level dead time, absolute E1 repetition under load and delays after advertising timeout remain unmeasured. Test by presenting one correct E1 at varying offsets after expiry, including beyond 50 ms and 1 second, followed by a private poll. Expect no periodic blind band. A wrong ID should never switch the receiver.

**Verified local change.** Link9 let pending E4 consume every eligible auxiliary opportunity and rotated shared discovery across sleeping bonds. Link10 reserves a due E1 for the focused bond at 500–999 ms since last reply, or the moving bond through 1499 ms during E4 transmission. It requires no live peer, an eligible bond and 1250 µs room. Existing 40 ms focused and 8 ms search minimum intervals remain. Other discovery resumes normal rotation. This is a scheduling choice. No extra beacon burst or forced E2 sequence was added.

## 3. Configuration

**Verified setup paths.** Proteus 0x9926 → 0x18be8 and Ibex 0x3ae8c override their templates at 0x24b90 and 0x542d8. Proteus copies settings at 0x16570. See mode and CRC at 0x16624–0x166fa, 0x15b84 and packet packing at 0x15d84–0x15dca → 0x15cd0. Compare OpenPuck/radio.cpp and poll_engine.cpp.

| Setting | Proteus initialization | OpenPuck |
|---|---|---|
| Mode, ramp | BLE 2 Mbit PHY, fast | Same proprietary packet use |
| Power request | +6 dBm via 0x15bd0 | +8 dBm unchanged |
| PCNF0 | 0x01030008, 16-bit preamble, length 8, S0 absent, S1 3 | Link9 0x00030008. Link10 D packet exchanges use 0x01030008 |
| PCNF1 | 0x01040080, big endian, four base bytes plus prefix, no whitening | 0x01040060. Keep 96-byte limit for 100-byte DMA arrays |
| CRC | 16 bits, 0x11021, seed 0xffff, address included | Same |

**Unresolved.** Actual radiated power, later overrides, explicit TIFS programming and a universal Valve poll period. TIMER compare writes are insufficient evidence for RADIO.TIFS. OpenPuck D schedules 4 ms frames. Its one-byte E3 budget is 112 + 4 + 1200 = 1316 µs from launch. A 2.5 ms receive wait does not describe D. Expect D to show bit 24 set at arm and A to retain its prior setting. Check initial connection, CRC failures per attempt and delivery under matched conditions. A difference in configured preamble alone cannot predict an improvement.

## 4. Retransmission and ACKs

**Verified.** Template delay is 600 µs, but the wrappers set retry count to zero. See 0x165fe, 0x1625a (compare values 173 and 560) and 0x163e2. The event wait of 656 ticks around 0x97dc is a watchdog. The outer loop at 0xa880–0xa8f0 retries primary for about 328 ticks, then rotates populated entries until expiry. 0xa7d6 applies the loss penalty. Per-pipe enqueue advances PID modulo four at 0x167cc–0x16834. On the failure branch at 0x9874–0x9880 a nonzero pipe rolls it back at 0x16ab0.

**Inferred.** Retrying on that pipe can reuse the prior PID. **Unresolved.** Which traffic uses each pipe and how often an ACK alone goes missing. Capture repeated identical polls with a missing response, compare pipe zero against private pipes and look for same-PID retries without a mandatory 600 µs repeat. OpenPuck retains immediate retry PID and its existing next-poll policy.

## 5. Scoring weights

**Verified.** 0x9442–0x94a2 parses four decimal settings for distance, error rate, smoothed noise and peak noise. Initial values are 1000, 1000, 500, 0. Writes target 0x20008fd8, 0x20008fd4, 0x20008fd0 and 0x2000d0f0. Expect manual changes to alter rankings on identical observations. **Unresolved.** Automatic weight tuning during play. Identical rankings with identical history before and after a fade would support fixed weights. Leave peak weight off.

## Single build test

Use Normal and Auto with one controller, rumble enabled and the usual dock position. Compare against Link9 under matched conditions. Save via Steam + Y for two seconds and keep power for five more seconds. Copy the latest session using the included panel. Check D share and map responses first. Compare freeze episodes per connected minute and gaps of 500–2499 ms separately from longer losses.

Tag 8 in the same 240-byte archive counts targeted E1 arms, those that deferred an E4, completed 500–2499 ms fresh-input gaps, earliest targeted age, longest such gap and F3 counts. Three detailed freezes fit instead of four. An arm does not prove delivery. A zero deferral count means this run cannot demonstrate relief of E4 contention. A reduction in short freezes alone cannot be credited to discovery after 500 ms. Use the Link9 rollback if connection regresses. Neither board has been tested over the air.

## Link11 • 0.14.0 • What can happen before 500 ms

The same two application images were traced further. The strongest distinction for this test is between a missing radio response, an empty acknowledgment and a new input report. Link10 collapsed the first two on the E3 path. The earlier Link7 summary cannot distinguish them retroactively.

### Ibex response and report production

**Verified.** Ibex 0x378b0–0x37914 checks CRC status, then compares the previous received CRC and two-bit PID per receive pipe. Both must match to take the repeat branch at 0x37a16. That branch suppresses the new receive indication at 0x379ea and skips advancing an already transmitted payload at 0x37964. The duplicate key contains no channel number. Sharing just a PID across different commands is insufficient to establish a collision. Expect an identical retry to leave the same pending report in place, while a new PID can advance it.

**Verified.** The request bit at 0x37914–0x37922 gates acknowledgment with selective ACK enabled. In dynamic payload mode the interrupt checks queue occupancy and pipe head at 0x3793a–0x37958. On a new packet it can retire the prior head at 0x37962–0x37994. A missing head or exhausted queue produces length zero at 0x37a22–0x37a30. The low three header bits are echoed at 0x379b0. This happens before application dispatch. No special E3 command is necessary for an empty ACK. Expect an empty response when an ACK is requested and nothing remains for this pipe.

**Verified.** Ibex 0x18122–0x18130 handles a new E3 by passing current time plus 68 ticks to 0x1aee0. The callback at 0x1e0fc stores that deadline and wakes the worker. The callback pointer at 0x6ca68 initializes 0x200020dc via 0x246c0, the registered node at 0x1dfd4 plus 12. At 0x1e4a4–0x1e510 the worker compensates for processing time before producing a report via 0x1e5b8 and 0x1b710. The 0x42 sequence increments at 0x1b758. The connected radio route at 0x20860 accepts 0x42 and 0x45, checks the two-entry limit via 0x3858c, builds F1 and queues it at 0x2092a. The full-queue path discards the offered update. Expect 68 / 32768 seconds (2.075 ms) as a work target relative to command processing, with observable jitter. This is neither a fixed ACK delay nor proof of a free-running report frequency.

**Inferred.** A separate relay consumes a queued payload if it is new and requests an ACK. It may arrive after the next input was queued, leaving the next E3 with an empty ACK. An early relay can instead consume the old payload before the new one is ready. A combined E3 has one radio request and still dispatches the type 5 record at 0x18210. Test with comparable rumble-on and rumble-off sessions. **Unresolved.** Neither the normal incidence nor the fraction of real freezes explained by this path is knowable from static inspection. A synthetic producer in tests/ack.cpp models one possible schedule, including early and late relays. It does not emulate firmware execution.

### Proteus and receiver behavior

**Verified.** Proteus 0x16360–0x163aa records TX success for a valid ACK even when the payload-length check skips enqueue. At 0x985a–0x98bc a payload event returns 1, success without payload returns 0 and failure returns -1. Both 0xa8ae and 0xa8e2 exit retry on a nonnegative value. Failure delay selection at 0x9fd8–0xa00e uses a shifting seed and chooses 500, 1000 or 1500 µs before conversion to ticks via 0x1d160 and 0x1b2bc. These are post-failure delays. Copying them directly after OpenPuck's longer receive deadline could overrun a frame. No retry timer change in this build.

**Verified.** The Proteus connection path sets a pending version request at 0xacf2–0xacf8. 0xa65a–0xa6bc and 0x22d2c build E7 00 01. Ibex dispatch at 0x1804a, 0x18054 and 0x18240 selects version 1 and queues a two-byte F3 via 0x18098 and 0x4f56a. Expect F3 01 on a subsequent exchange if delivered. Ibex E4 copies map entries at 0x180cc independently of this version byte. A successful version exchange by itself does not prove a three-channel map.

### Test build and interpretation

* D requests v1 once before eligible solo Auto map setup. A long return rearms the request. A version ACK never confirms a map. E4 still proceeds without an F3 reply. Manual channel lock bypasses map setup.
* Only an established, powered-on D slot with valid CRC, zero length and matching E3 header gets empty contact credit. This refreshes radio presence, ends the same-poll retry and clears ordinary channel search. It supplies no buttons, never verifies a migration and cannot finish a fresh-input gap. The stale-control release uses the last fresh input timestamp at 300 ms. Emergency recovery, pairing storage, gyro and rumble settings remain intact.
* Tag 9 replaces tag 8 for new records. It retains three detailed freezes and adds empty E3 ACK counts, including overlapping subsets off primary, on the first E3 attempt within 8 ms of a separate relay, and 10–499 ms after fresh input. The last category includes early stalls below the 40 ms stutter threshold. Plus signs indicate saturation. The panel still reads tag 8. A zero gap subset would weaken this hypothesis. A high count alone cannot prove causation. Compare freezes per connected minute with Link10 at the same placement.
* The register replay injects 101 consecutive matching empty ACKs over 400 ms and checks radio presence, one home attempt per frame and no new captures. A separate fixed-input policy test compares 100 empty observations at 4 ms spacing. Link10 selects a backup 65 times and Link11 zero. That comparison forces identical observations independent of tuning. It is not a prediction of actual channel visits or freezes prevented.

## Link12 0.15.0 • reply size and acquisition time

**Test question.** Do valid replies exceed the old receive limit, and does changing the timing of a retry reduce visible freezes? The cabinet results predate this build. No test here measures reception in a real room.

### Evidence from the newer package

The Steam macOS client manifest 1797451042 lists the hardware archive with suffix fe7aef389313240cddb3ce645b5729f930b50ad1. The mapping convention above still applies. Only the notes and independent OpenPuck implementation are included.

| Input | SHA-256 |
|---|---|
| Hardware archive | 9f1dd96e755c0f3ad9f78fd1d62903d6204d7f8352ed3086370bede0c191ecb9 |
| Ibex 6B19C043 application | ab40b7572bfd8db74643964822dcd34b376130e7da6e1226c94c89084c31dd36 |
| Proteus 6AC6869B application | ee8e23acf14e8280edc4b94cb83cb9a7151e5ed8828000d98cd353b9f8cb747e |

**Verified in Ibex.** In the state 4 path at 0x20860, a 0x42 or 0x45 report passes the queue check at 0x20880. The F1 builder can prepend a type 4 record at 0x208b6–0x208e0, then emits a type 6 input at 0x208e4–0x20916. The table at 0x5ecf1 gives lengths excluding the identifier. Including it, 0x42 occupies 54 bytes and 0x45 occupies 46. The loop at 0x2091c and 0x20950–0x2099e can append other queued records, checking the resulting length against 127. The enqueue routine at 0x382ca–0x382d2 accepts lengths 1 through 128. The 328 and 426 tick search intervals, map copy, 68 tick work target and duplicate check remain visible at 0x17fbe, 0x1802a, 0x180cc, 0x18122–0x18130 and 0x378e6–0x378fc respectively.

**Inferred.** A packed reply can exceed OpenPuck's old 96-byte limit. A synthetic 105-byte F1 with five records exercises the size calculation. This does not establish which records actually coexist. **Prediction.** A positive large-F1 counter proves a CRC-valid packet with that header and size reached the new path. Zero over several ordinary sessions weakens the case that size mattered. Neither outcome attributes a specific prior freeze to length.

**Verified in Proteus.** The mode 4 table dispatch at 0x15b84–0x15b96 sets 160. The 1 MHz TIMER2 setup at 0x16694–0x1669c and 0x1625a–0x16262 give a compare at 173 µs. The acknowledged send sets up the transmit-to-receive transition at 0x160e2–0x1614c. The routing at 0x16b58–0x16be4 starts the timer through EGU on radio DISABLED. The transition at 0x1623c–0x1629a and routing at 0x16d90–0x16dd8 connect ADDRESS to timer shutdown and compare 0 to radio disable. This bounds acquisition of a reply address. The payload can finish later. Compare 1 at 560 belongs to a separate path. The failure loop calls 0x9fd8 and 0x1d160 at 0xa8ec. Two low bits choose 1500, 500, 1000, 1000 µs before tick conversion. Real spacing includes processing, scheduling and tick rounding.

**Verified for the private packet ID.** At 0x1d44a–0x1d454 and 0xafe8–0xb024 the instance index plus one goes to offset 6056. The E3 path at 0xa66c, 0xa814, 0xa83e and 0x22c88–0x22ca2 copies that value to the pipe field. The enqueue at 0x16834–0x16850 advances its counter. The failed send at 0x9874–0x9880 attempts a decrement via 0x16ab0, conditional on idle state and a valid pipe. An uninterrupted retry can therefore reuse the same ID. **Prediction.** In a capture of a private transaction with lost replies, look for matching IDs and unchanged payloads on adjacent retries. Whether every failure actually takes the decrement remains unresolved.

### OpenPuck choices and limits

* D temporarily uses MAXLEN 128 with a 132-byte receive buffer and restores PCNF1 when releasing the radio. Legacy transfers retain 96. Parsing stops at a record that extends past the current response, even if the previous response left plausible bytes in RAM. The separate relay receives 750 µs after its transmit allowance to accommodate longer packets, with a larger admission budget. A retry reserves additional space for combined rumble bytes.
* With Reply timing on, first home E3 attempts measure the address against launch. Subtract 4 µs per additional transmitted byte for comparison to a bare E3. The hardware cuts silent reception from 1316 to 316 µs for a bare request. The 316 µs threshold includes the existing 116 µs transmit allowance and 200 µs of margin for acquisition. These values are OpenPuck choices. Proteus starts its timer later, at TX disabled. Once an address arrives, the full completion deadline still protects against an unfinished packet.
* TIMER1 CC0 switches from TX launch to RX address capture after TX disabled. CC3 switches from acquisition compare to RX end capture. PPI channels 12–14 and groups 3 and 4 are optional. Busy resources leave the original wide receive path in place. No new interrupt handler or polling loop is required.
* Each slot starts wide. Eight CRC-valid measurements permit early cutoff. Every seventeenth eligible attempt stays wide. A missing capture on a valid reply or a normalized arrival at or past 300 µs vetoes gating for that slot until reboot. Wide retries, backups and reconciliation remain available. An isolated late packet between checks can still be lost.
* One same-payload retry can fit in a 4 ms frame. A local pseudorandom generator selects among Valve's three nominal delays, stepping down in 500 µs increments if necessary. The existing launch guard and foreground latency are additional. The ID advances on a new poll. In a model where every outgoing poll lands but replies vanish for 500 ms, keeping a single bare E3 ID throughout produced one new work request versus 125 with separate IDs. This is a model of the duplicate check, not a measurement of report freshness.
* The saved 108-byte policy report keeps its layout through byte 97. Bytes 98–100 and 101–103 are saturating little-endian counts of gated attempts and early closes. Bytes 104–105 count CRC-valid F1 replies of length 97–128 on D poll, retry, relay and setup paths. Byte 106 has high nibble C and a low bit per vetoed controller. Byte 107 stores peak normalized valid arrival rounded up in 4 µs units. The new panel reads previous 160 µs bins and new 500 µs bins separately. Timing counters aggregate across slots. Resetting live counters preserves the timing veto. Use the paired panel for accurate labels.

### Hardware check

Start with Normal and Auto on one controller. Check live input near the computer, then play in the usual location with rumble enabled. Save with Steam + Y and copy the latest session. Check D share, hardware faults, gated attempts, early closes, timing veto, long F1 count and freezes per connected minute. An early close means no address at the cutoff. It cannot prove that a later reply would have been absent. The millisecond saved at the cutoff is time available for scheduling. Actual retry time may be earlier or later than Link11.

For a comparison, switch off Reply timing in Advanced radio settings with controllers off. This retains the wider payload support but uses full waits and immediate retries. Repeat on, off, off, on at matched placement and duration. This tests timing as a bundle. The Link11 rollback is the prior algorithm. No controller firmware version, field performance gain or cause of the original loss has been established by these static and host tests.

## 0.15.1 · Testing home-channel CRC errors

**Observed in the earlier export.** The last eight listed stalls had a CRC
failure 2–16 ms after the preceding input. The −79 to −82 dBm values describe
the preceding successful receptions. There is no paired signal measurement
for the damaged frames in that export. Eight recent stalls are a sample
from one part of the run.

**Hypothesis.** Some losses are short bursts of damaged replies on home.
In that case, visiting backup channels may delay recovery. An address match
with a failed CRC provides weak evidence of contact. It cannot authenticate
the sender, establish the direction of every loss or predict the next channel.
Misleading signals may postpone a useful backup visit.

**Test.** With controllers off, select Normal, Auto channel and Home CRC
hold → Compare. Replug, use one controller, and keep position and game fixed.
End with Steam + Y for two seconds and keep power for ten seconds. Check
Sessions → Latest for duration and D poll share. Download the report.
Repeat on different runs. Leave Reply timing unchanged.

- On clears only the search clock when an eligible private E3 on home ends
  in CRCERROR. The map must be confirmed and the solo search available.
  Discovery, handoff, reconciliation, relays and alternate channels cannot
  supply this hint. The error still counts, input still expires and ordinary
  retries remain possible. Off retains the previous search policy.
- Compare starts with On. Each controller alternates on completed episodes.
  The first eligible error starts the clock and the next fresh input stops
  it. Repeated errors stay in the same arm. The export reports episodes
  lasting at least 100 ms over completed episodes in each arm. A still-open
  episode is excluded. Changing mode clears comparison counts on the next
  observation. Use a fresh boot for consistent run totals.
- Compare the two fractions with their denominators. They measure time
  **after the first eligible error**, unlike the overall freeze counter
  measured from the preceding input. Search resets count clears of a pending,
  unexpired miss clock, including before the first alternate visit. They do
  not count prevented visits. Alternation cannot eliminate effects from
  changing channels or clustered fades.
- The signal table counts CRC errors over all sampled D poll and retry
  receptions in each band, across channels and arms. It follows the same
  activity filter as D attempt totals. It excludes timeouts, absent readings
  and sentinel magnitudes. A higher fraction at low signal supports a
  reception-margin hypothesis. Strong readings can include interference.
  Neither pattern proves a cause or indicates which frames were truncated.

**Cost and compatibility.** The code clears RSSIEND before arming and reads
the completed sample before release. Aggregation runs outside the interrupt
with fixed memory, no extra sampling windows, flash operations or USB reads.
Measure actual scheduling cost on the board using late starts, hardware
faults and USB gaps. Archive size, three full timelines and settings size
are unchanged. Tag 10 replaces tags 6 and 7. It packs 18 bytes of migration
counters, three 24-bit received/error pairs and ten bytes of policy results.
Narrowed migration counters display 255+ or 65535+ at saturation. Signal
bands stop after 16,777,215 samples each. Comparison totals stop at 65,535
per arm, and resets saturate at 16,383. The updated panel decodes older
records. The per-board setting uses reserved byte 0 (C0 off, C1 on, C2
compare, otherwise on). Archive status bytes 30–31 advertise support and
mode. Write ID 13 uses the existing idle-only settings path.

## Link12 0.15.2 • Packet ID wrap during backup search

**Verified in the dispatcher.** A new D poll advances the two-bit packet
ID. Its retry uses the same bytes and ID. After an answered bare E3 with ID
p and three unanswered polls, the next new poll can start on a backup with
ID p again. For identical bare polls this also repeats the CRC. The Ibex
duplicate check described above does not include the frequency.

**Inferred consequence.** If the controller missed all three requests it
can replay the report already delivered at p. If it heard the first one
and only the response was lost, p+1 can also be a duplicate. A replay in
that case may have a sequence number the receiver has never seen. A high
fresh count on a backup alone cannot establish prompt recovery.

**OpenPuck experiment.** On the fourth new poll after a matching bare E3
answer, substitute p+2 modulo four only when the ID wraps to p and the
poll starts on a backup. The retry preserves the chosen ID. A matching
answer advances the counter from the substituted ID. On silence the
normal sequence continues. Each slot tracks its own wrap. Combined payloads
do not arm this rule. No new packets, settings or archive fields are needed.
The choice of p+2 is a receiver heuristic. Valve's choice is unresolved.

**Test and prediction.** The register replay in tests/pid_wrap.cpp models
a two-entry queue, both clock behaviors on duplicates, and separate losses
on polls and replies. It checks for actual fresh input on both backups
across the suite. A clean first backup can eliminate the need to visit the
second. The model cannot determine which direction failed in a real room.
On hardware keep channel selection, CRC hold, reply timing, rumble and
placement constant. Compare 40–99 ms gaps per connected minute, freezes
and episodes per minute, backup response counts, and fresh home input
following a backup. Report a channel with zero replies as unobserved.

## Link13 0.16.0 • When to move and when to stop negotiating

Rechecked the two application images from the 1797451042 package above.
The references below use Proteus 6AC6869B and Ibex 6B19C043. Verified
refers to control flow in these builds. It does not establish the version
running on a particular controller or the RF conditions in a room.

### Count completed exchanges

**Verified.** Proteus clears the primary failure count at 0xa6ec. The
attempt loop at 0xa880–0xa8f4 increments that counter on a primary failure
at 0xa8b2. A failed alternate bypasses the increment at 0xa8e8. Retries
can span many attempts inside this loop. On exit 0xa70a–0xa73a shifts the
11-bit history once, inserting a bit if the counter is nonzero. The
actual number of failures is accounted for separately at 0xa746–0xa75e.
A successful alternate has its own path at 0xa942–0xa98a. The other path
counts set bits via 0x8e96 at 0xa9ec and takes the move branch above two.
History clears at 0xa980 or 0xaa22.

**OpenPuck adaptation.** Keep the 4 ms frames. Carry one bit of pending
primary loss per controller across unanswered polls. Close the exchange
on an accepted reply. A matching empty ACK can close contact but cannot
supply input or initiate a move. A nonempty backup success can still
request an immediate move, subject to the existing safety checks and
five-second cooldown. Expiry, channel changes and session resets discard
stale history. The 500 ms history boundary is a local guard. This is an
approximation of the transaction boundary in a different scheduler.

**Test.** In a paired replay against 0.15.2, each of the 2,048 eleven-
exchange histories ran with two shapes of impairment. With a successful
immediate retry both versions requested a move in 1,981 histories. When
each impairment lasted three missing poll/retry pairs followed by one
clean home reply, requests fell from 2,047 to 1,981. The 66 differences
were exactly the histories with one or two impaired exchanges. Both
counted all 67,584 failed attempts in that second sweep. This isolates the
trigger under synthetic home-only traffic, before applying moves. It
cannot estimate a percentage improvement in play. See tests/adaptive.cpp.

### Reuse a verified map

**Verified.** Proteus sends a three-entry primary, 2, 80 map at
0x1d2da–0x1d31e and commits it on the success path at 0x1d29c–0x1d2d0.
Ibex handles E4 at 0x180cc–0x1810a, copying the map before checking for a
retune. E3 schedules separate report work at 0x18122. The discovery E1
path at 0x184a8–0x184be clears alternate entries.

**Inferred and guarded.** A redundant setup E4 after a successful move
can take radio time away from input. Reuse is limited to an existing
confirmed map and a version-one negotiation, a matching move ACK, then a
later fresh input on the intended channel within a move shorter than
250 ms. The time guard is local. An ACK by itself is insufficient.
Discovery, reconnect, uncertain negotiation, reversal and recovery
require the usual setup. Only real setup requests count in setup totals.
Tests in tests/ack.cpp and tests/link5.cpp cover both outcomes.

### Let old channel losses expire

**Verified.** Proteus adds partial evidence via 0x1d38c on the paths at
0xa94c and 0xa9f4. The interval path at 0xaa4e–0xaa82 replaces evidence
via 0x1d358. A periodic timer at 0xb4e4–0xb52a uses 0x1e0000 ticks
(60 s at 32,768 Hz). Its callback at 0xb4c4–0xb4e0 multiplies 39 loss
estimates by 0.90. See the timer paths at 0x1b924 and 0x1b7f2–0x1b882
and the scorer at 0x96bc. The scoring weights above are unchanged.

**OpenPuck adaptation.** Retain physical home-attempt counts, accumulate
short visits and refresh the estimate after a successful home attempt
more than 500 ms into a continuous window or after 1,024 attempts. At
selection only, discount loss by 10% per full idle minute since the last
evidence using fixed-point arithmetic. This avoids a new periodic task.
The protected rollback target remains excluded. No new flash records,
USB polling or raw packet logging are required.

### What to check in the next session

**Unresolved.** Fewer moves may reduce short stalls, or they may leave
the receiver on a noisy channel too long. Compare burst-triggered moves,
setup requests and 40–99 ms gaps per connected minute. Check freezes,
long gaps, backup replies and the next home input separately. Glide
calculates the new summaries from existing counts. A missing denominator
is not a zero success rate. Keep one controller, Auto, the same CRC hold
and timing settings, rumble, and placement. A comparison to 0.15.1 also
includes the 0.15.2 packet ID change. Use 0.15.2 to isolate this release.
