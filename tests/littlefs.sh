#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
core=${1:-"$HOME/.arduino15/packages/adafruit/hardware/nrf52/1.7.0"}
lfs="$core/libraries/Adafruit_LittleFS/src/littlefs"
for name in lfs lfs_util; do
    "${CC:-cc}" -O1 -c "$lfs/$name.c" -o "$work/$name.o"
done
"${CXX:-c++}" -std=c++11 -Wall -Wextra -Werror -DWITH_LITTLEFS -IOpenPuck -I"$lfs" \
    tests/storage.cpp "$work/lfs.o" "$work/lfs_util.o" -o "$work/storage"
"$work/storage"
