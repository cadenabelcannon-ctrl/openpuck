# Link6 R1 · Switch Pro

Experimental radio scheduler for one active controller. Both releases target previously working OpenPuck installations. Use the kit matching your board. The R1 source includes a local Chrome configurator in docs/index.html.

## First run

1. Copy your last saved session. Export a settings backup from Backup & clone, separately for each puck. Use START-HERE.txt in the kit to flash the application. Keep the old firmware handy.
2. Open OpenPuck-Link6.html in Chrome on the Mac and verify build 0.9.67-l6r1. Select Switch Pro + gyro with Remember last mode on. Under Connection quality select D · Link6 scheduler. Previously saved B and C selections load as D. A stays selectable.
3. Click Cabinet Auto, keep standard recovery enabled and leave Emergency switch to A off for a controlled test. This separate option is independent of the presets. With only one controller powered up, check that the input indicator is green, the interrupt count rises and your paddle profiles match. Power-cycle and confirm it connects again.
4. Move the puck to the Switch dock, keeping the same board, port, cabinet and seating position. There is no startup wait for the scanner. Test taps, held movement, gyro, rumble and one controller restart before a longer play session. Record felt interruptions separately.
5. Hold Steam + Y for two seconds, then keep the puck powered and all controllers off for ten seconds. Connect to the Mac and use Last saved Switch session → Copy session. Save the text before the next shutdown. Check D share and any emergency warning. Live counts on the Mac reflect the new boot.
6. For a comparison use the Link5 firmware and panel in Rollback. Keep the same conditions and compare freeze clusters per connected minute, longest gap and noticeable interruptions. Repeat in reverse order if possible. Extras off still runs the new scheduler.

If D fails to connect, select A manually in Chrome or roll back. Copy the session first. Link5 cannot display the new record. No re-pairing or factory reset is part of an update.

## Reading the timeline

The saved record covers the controller that requested shutdown. The newest eight completed D gaps of 100 ms to under 2.5 seconds show elapsed milliseconds since the last fresh input. Longer gaps, including power cycles, count separately. A missing observation appears as a dash.

- First timeout is the end of an unanswered receive window. Corrupt is the first observed CRC error. A corrupt packet cannot establish its sender or when the signal returned.
- Valid is the first accepted F1 or F3 response or fresh report. Fresh is the first decoded new input. Neither reveals what happened while the receiver was listening elsewhere.
- USB is the first new sample queued after the freeze. Stable is the fifth consecutive fresh sample with spacing of at most 12 ms. Launch spacing includes retries and saturates at 65.535 ms.
- Percentiles measure the age of the latest radio sample when a fresh USB report is queued. The bins are 250 µs wide and saturate at 16 ms. They exclude intervals with no new input. They cannot measure display latency.
- The older session counters use loop time. The new timeline uses hardware timestamps. Near thresholds the counts can differ. Completion, deferred work, scan, beacon and extended retry counts cover the whole boot or reset interval.

## Implementation and limits

D uses TIMER1, PPI channels 8–11 and the RADIO disabled interrupt. One hardware transaction owns the buffer. The interrupt publishes a completion and the foreground consumes it, decodes input and plans subsequent work. An independent millisecond timeout handles a stalled timer. The USB path continues to run between transactions. A delayed interrupt can be serviced by the deadline check.

During normal D play, polls, retries, rumble, both beacon types, background scans and single-participant channel commands use the same driver. Keepalives and discovery have independent search cursors. Extra retry opportunities during 300–1000 ms fades leave alternate frames for beacons. D channel selection considers measured proposals and a journal-qualified alternative during severe sustained loss. A measured trial can return to its prior channel. Explicit manual radio work, multi-participant handoffs, pre-acquisition scanning, journal maintenance and A retain separate code paths.

Emergency A is off by default. Enabling it allows three consecutive failed hardware transactions to latch A until a restart or explicit polling-mode reset. A missed reply or CRC failure is a completed transaction. A resource conflict before launch pauses D without seizing another peripheral. There is no persistent automatic fallback across boots.

The session keeps the old prefix and adds tagged Link6 telemetry. A 12-byte capability extension to B7 advertises the saved B8 frame. Field 105 controls emergency A. Host verification uses bash tests/link5.sh (includes Link6), make check and builds for both boards. Hardware results are pending.
