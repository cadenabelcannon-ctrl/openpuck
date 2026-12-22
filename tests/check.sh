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
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -I"$work" -IOpenPuck tests/stream_modes.cpp -o "$work/stream_modes"
"$work/stream_modes"
mkdir "$work/relay"
cp OpenPuck/haptics.{cpp,h} "$work/relay/"
touch "$work/relay/"{config.h,bonds.h,rf_link.h,usb_tx.h,puck_hid.h,fault_diag.h,Adafruit_TinyUSB.h,Arduino.h}
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie -I"$work/relay" -IOpenPuck tests/relay_mode.cpp -o "$work/relay_mode"
"$work/relay_mode"
