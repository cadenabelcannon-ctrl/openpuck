#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags=(-std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie)
# Shadow only the target-specific headers. Keep the driver under test intact.
cp OpenPuck/poll_engine.cpp "$work/"
# Run the same slot dispatch and completion code as the firmware.
cp OpenPuck/rf_session_dispatch.h "$work/dispatch.inc"
touch "$work/config.h" "$work/radio.h"
"${CXX:-c++}" "${flags[@]}" -I"$work" -IOpenPuck tests/link3_peripherals.cpp -o "$work/hw"
"${CXX:-c++}" "${flags[@]}" -O1 -I"$work" -IOpenPuck tests/pid_wrap.cpp -o "$work/pid"
"${CXX:-c++}" "${flags[@]}" -IOpenPuck tests/link_stability.cpp OpenPuck/link_stats.cpp -o "$work/link"
"$work/hw"
for mode in {0..12}; do
    "$work/hw" timing "$mode" >"$work/log" || { cat "$work/log"; exit 1; }
done
echo "All 13 modes passed D dispatch, recovery, map setup, peers and manual A on the register model"
"$work/link"
"$work/pid" >/dev/null
echo "Backup packet ID replay passed (24 simulated loss scenarios)"
