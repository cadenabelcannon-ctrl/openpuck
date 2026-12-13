# Link3 Switch Pro experiment

D tests whether letting USB run while the radio waits for a reply reduces long input freezes. C is the closest control. Both schedule a poll every 4 ms and give it priority over rumble. D also changes how button edges and queued rumble are handled, so a difference tests the whole design.

## Scope

Select D in the branch configurator under **Connection quality → Switch Pro polling**. Existing preferences survive the upgrade. The default is A. D needs one saved bond, Switch Pro mode, the usual 250 Hz settings and an established connection. Pairing, beacons, channel handoff and multi-controller operation keep their existing paths.

TIMER1 and PPI channels 8 through 11 with group 5 handle timed transmission, one turn to receive, receive cutoff and END timestamps. The main loop owns the DMA buffer for one transaction, services USB through its existing writer, and checks for completion before allowing other radio work. Input, optional retry and optional relay run as separate transactions. A busy USB endpoint can still delay reports. Four digital transitions fit in the queue. Overflow or a 20 ms backlog discards history in favor of current controls.

Eight unsuccessful poll cycles after a working D session hand control to A. Three consecutive fresh reports from that slot allow D another try. A failed start or restart, a peripheral fault or a third fade in the one-second window keeps A active until a mode change or reboot.

## Validation

Run `make check`, `bash tests/link3.sh`, `make build` and `make build-raytac`. The host tests use a C++11 compiler with address and undefined behavior sanitizers. They exercise scheduling, rollover, input buffering, recovery and saved statistics. A register model drives the production poll engine with simulated peripheral events. Hardware timing, controller behavior, antenna performance and Switch USB delivery require physical testing.

1. Back up the puck. Use a Pro Micro with its matching firmware and leave other cloned receivers unplugged. Check Switch Pro + gyro, Remember last mode, one bond and hitch moves off.
2. In D verify buttons, sticks, paddles, gyro, rumble start and stop, shutdown and reconnect. Compare C and D in equal sessions, keeping dock location, controller position and game fixed. Repeat in reverse order.
3. After each run hold Steam + Y for two seconds, leave the receiver powered for five more seconds and import the saved session on the computer before the next run. Note perceived freezes separately.
4. Check the actual cycle shares and hardware faults first. Compare freezes per minute, longest input gap and longest USB queue interval. The RF sample age measures time from the newest received packet to queuing a report. It excludes USB delivery, game processing and display latency. A long queue interval alone cannot identify its cause.
