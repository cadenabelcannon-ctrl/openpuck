#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp OpenPuck/rf_channel_survey.h "$work/scanner.inc"
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -I"$work" -IOpenPuck tests/link5.cpp -o "$work/l5"
"$work/l5"
bash tests/link3.sh
node tests/link4_panel.js
