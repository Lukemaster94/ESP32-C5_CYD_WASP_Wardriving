#!/bin/sh
# Builds the Nest screens for the PC and saves one PPM per screen.
# Usage: tools/ui-sim/run.sh [output folder]
set -e
here=$(cd "$(dirname "$0")" && pwd)
nest="$here/../../firmware/nest"
out=${1:-"$here/out"}
mkdir -p "$out"
g++ -std=gnu++17 -Wall -Wextra -fsanitize=address,undefined -I"$here/stubs" -I"$nest" \
  "$here/sim.cpp" "$nest/nest_display.cpp" "$nest/nest_gfx.cpp" "$nest/nest_files.cpp" "$nest/nest_ui.cpp" \
  "$nest/nest_setup.cpp" "$nest/nest_config.cpp" "$nest/nest_qr.cpp" "$nest/nest_ignore.cpp" "$nest/nest_zone.cpp" "$nest/nest_trip.cpp" "$nest/nest_antenna_test.cpp" "$nest/nest_drones.cpp" \
  -o "$out/ui-sim"
g++ -std=gnu++17 -Wall -Wextra -fsanitize=address,undefined -I"$here/disk" -I"$here/stubs" -I"$nest" \
  "$here/known_test.cpp" "$nest/nest_known.cpp" -o "$out/known-test"
g++ -std=gnu++17 -O2 -Wall -Wextra "$here/share_test.cpp" -I"$nest" -o "$out/share-test"
cd "$out" && ./share-test && ./known-test && ./ui-sim > ui-sim.log || { tail -20 ui-sim.log; exit 1; }
if grep "too many" ui-sim.log; then exit 1; fi
tail -1 ui-sim.log
