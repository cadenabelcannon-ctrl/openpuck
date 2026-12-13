#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags=(-std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie)
# Shadow only the target-specific headers. Keep the driver under test intact.
cp OpenPuck/poll_engine.cpp "$work/"
touch "$work/config.h" "$work/radio.h"
"${CXX:-c++}" "${flags[@]}" -I"$work" -IOpenPuck tests/link3_peripherals.cpp -o "$work/hw"
"${CXX:-c++}" "${flags[@]}" -IOpenPuck tests/link_stability.cpp OpenPuck/{link_stats,hitch_policy}.cpp -o "$work/link"
"$work/hw"
"$work/link"
