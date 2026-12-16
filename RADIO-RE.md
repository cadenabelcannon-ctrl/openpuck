# Switch radio investigation • Link10 0.13.0

**Result.** The Ibex controller has a long channel 2 discovery state after losing its private channel map. A 50 ms queue timeout inside that state can easily be mistaken for a listening window. Link10 keeps the existing beacon intervals but gives the correct bond priority when discovery is due. It also matches the Proteus 2 Mbit preamble in D and corrects protocol diagnostics.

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
