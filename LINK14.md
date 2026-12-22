# Link14 · 0.17.0

The receiver now uses the same radio settings across all 13 USB modes.
Normal selects D with emergency recovery. D only disables that recovery.
An explicit A setting remains A. Set the session channel to Auto for channel
selection and use one active controller for the Home CRC hold comparison.
A manual lock follows the receiver when changing modes.

## Input delivery

| USB mode IDs | Modes | Delivery |
| --- | --- | --- |
| 0, 3 | Steam, Lizard | Forward reports as they arrive |
| 1, 10 | Xbox 360, original Xbox | Translate input as it arrives |
| 2, 4 | HORIPAD, Switch Pro | Timed HID stream |
| 5–8 | DualSense and DS4 including clean PC variants | Timed HID stream |
| 9, 11, 12 | PS3, DirectInput, SInput | Timed HID stream |

The radio handles polling, retry timing, search, channel migration and
recovery in D. Each USB mode keeps its own report layout and features.
The DualSense modes target computers. This change adds no PS5 console support.

During D exchanges only the active timed sender may service its USB stream.
Its cadence belongs to the USB port. Fresh button transitions belong to the
paired controller, including multiple input reports in one radio reply.
Each controller retains up to four pending changes for up to 20 ms.
On overflow or expiry, the newest state wins. Motion and analog axes use
the latest sample. After 300 ms without fresh controls, the firmware clears
held input even when empty acknowledgements keep arriving.

## Checking a run

1. Back up the receiver and export any sessions to keep. Install the matching
   firmware and open the 0.17.0 panel. Confirm Firmware build after reconnecting.
2. With controllers off, select Normal and Auto. Check the active mode,
   controls and rumble where supported. Test a quick tap, a long hold and
   release, and reconnection. Repeat with more controllers if used.
3. Hold Steam + Y for two seconds in the test mode. Keep the receiver powered
   with all controllers off for at least ten seconds. Wait for confirmation
   when the panel is connected. Unplugging by itself does not request a save.
4. Clean USB modes omit the panel interface. After saving, turn on the
   controller and hold all four rear paddles + A to return to Steam.
   Reconnect the panel and check Sessions, the saved mode, duration, D share,
   recovery, freeze episodes and radio delivery. Download the text report.

The five-entry archive now stores the mode in a reserved byte. Older records
remain readable. Queue timings describe timed streams only. They do not
measure end-to-end latency or the arrival of frames on a screen.

## Verification

Run `bash tests/check.sh` and `python3 tools/test-xinput.py`. The register
model exercises all mode IDs. Stream and relay tests cover button timing,
controller assignment, shutdown and command boundaries. Storage and panel
tests cover tagged sessions and older data. Physical USB enumeration,
rumble response, RF performance and console behavior require hardware testing.
