# Link3 R2 for Switch Pro

Select **D · Link3 asynchronous** on the R2 page. Existing selections survive a normal update. D works with one active controller and up to four saved pairings. Turn on just the controller you want to use. For simultaneous controllers, select A manually. B and C keep their previous eligibility and fallback rules. Other USB modes keep their original behavior.

## Radio ownership and recovery

In Switch Pro mode with D selected, every input request from acquisition through ordinary play, retry and reacquisition uses the asynchronous engine. It searches saved addresses in turn and gives the full 4 ms schedule to the responding controller. After eight missed cycles on a previously working slot it requests a session beacon. After 300 ms without a live slot, polling rotates through saved addresses again. Only the active or currently probed slot needs its beacons. Pairing, channel negotiation, radio stall reset and USB enumeration still use the shared firmware services. Channel changes can pause polling during quiet intervals.

D uses TIMER1, PPI channels 8–11 and group 5. TX launch, RX turnaround, packet timestamps and receive cutoff run in hardware. The main loop services USB between dispatch and completion with one USB writer. A peripheral failure delays the next D attempt by 32 ms, doubling to a 512 ms maximum. An incompatible diagnostic radio configuration pauses D. The existing independent wall-clock timeout bounds a stalled timer transaction. A persistent fault may leave the controller unresponsive. Connect over USB and select A manually if needed.

## Validation

Run `bash tests/link3.sh` with a C++11 compiler and address and undefined behavior sanitizers. Run `make check`, `make build` and `make build-raytac`. The register model injects events into the production poll driver. The dispatch replay runs the production slot selection and completion functions with synthetic replies, a simulated clock, stubbed decoding and no physical radio or console.

1. Back up the puck. Leave all saved pairings intact. Use Switch Pro + gyro, Remember last mode, D and hitch moves off. Reconnect and check the pairing count. R1 will still report multiple pairings forcing A.
2. Confirm the live last-input mode on a computer and check controller inputs on the Switch. Test gyro, rapid taps, paddles, rumble start and stop, shutdown and reconnect. Compare D with manually selected A in equal sessions at the same location. Repeat in reverse order.
3. At the end of each run hold Steam + Y for two seconds. Leave the puck powered with the controller off for at least five more seconds. Import the saved Switch session on the computer before another run. It covers the current boot or interval since reset.
4. Verify recorded poll shares and hardware faults. A fresh D-only test should show D 100%. A fault before a primary poll completes does not count as a completed D cycle. Counts begin at the first fresh input. R2 stores summary v5 while preserving v1–4 reads. The saved controller's cycle counts determine the displayed shares. Recovery attempts in D count eight-miss bursts, even when the radio subsequently recovers on its own.
5. Compare freezes per minute, longest gap, gaps of at least 2.5 seconds, USB queue gaps and what you felt. Sample age ends at the USB queue. It excludes console and display latency. No simulated result establishes wireless performance.
