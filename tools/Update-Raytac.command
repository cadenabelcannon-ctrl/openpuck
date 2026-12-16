#!/bin/bash
set -eu
cd "$(dirname "$0")"
tool="$HOME/OpenPuck-Raytac/nrfutil"
if [ ! -x "$tool" ]; then tool="$(command -v nrfutil || true)"; fi
[ -x "$tool" ] || { echo 'Nordic nrfutil with device tools is required.'; exit 1; }
package=Firmware/Link7-Raytac.zip
awk -v name="$package" '$2 == name {print}' SHA256SUMS.txt | shasum -a 256 -c -
"$tool" device list --traits nordicDfu
echo 'Continue only with a single Raytac MDBT50Q-CX-40 already running OpenPuck and S140 6.1.1.'
read -r -p 'Type LINK7 to update the application on this Raytac. ' answer
[ "$answer" = LINK7 ] || exit 1
"$tool" device program --firmware "$PWD/$package" --traits nordicDfu
