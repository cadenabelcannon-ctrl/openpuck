#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
bash tests/link5.sh
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -IOpenPuck tests/adaptive.cpp -o "$work/adaptive"
"$work/adaptive"
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -IOpenPuck tests/ack.cpp -o "$work/ack"
"$work/ack"
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -IOpenPuck tests/radio_memory.cpp -o "$work/memory"
"$work/memory"
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -IOpenPuck tests/storage.cpp -o "$work/storage"
"$work/storage"
node tests/archive_panel.js
touch "$work/Arduino.h"
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -I"$work" -IOpenPuck tests/clock.cpp -o "$work/clock"
"$work/clock"
