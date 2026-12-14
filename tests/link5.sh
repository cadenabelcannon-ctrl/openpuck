#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed -n '/^static uint32_t l5LastScan;/,/^static uint64_t hitchTargets/p' OpenPuck/rf_link.cpp | sed '$d' > "$work/scanner.inc"
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -I"$work" -IOpenPuck tests/link5.cpp -o "$work/l5"
"$work/l5"
bash tests/link3.sh
node tests/link4_panel.js
