#!/bin/sh
# builds the PC test harness (needs g++ and ArduinoJson 7)
# ./build.sh [PlantCare.ino] [ArduinoJson/src]
# makes two programs from the same firmware file, which is not changed:
#   harness_bench  simulator settings (3 s pulse, 2 mL/s, 36 mL cap, 60 s lockout), runs the 25 tests
#   harness_ship   shipping settings (2 s pulse, 20 mL/s, 400 mL cap, 1800 s lockout, 15 min wake)
set -e
cd "$(dirname "$0")"
FW=${1:-../PlantCare/PlantCare.ino}
[ -f "$FW" ] || FW=../firmware/PlantCare/PlantCare.ino   # repo layout
AJ=${2:-/tmp/aj/ArduinoJson/src}
[ -f "$FW" ] || { echo "firmware not found: $FW"; exit 1; }
mkdir -p build
cp "$FW" build/PlantCare_fw.cpp
BASE="g++ -std=gnu++17 -O1 -w -I. -Istubs -I$AJ -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -DARDUINOJSON_ENABLE_STD_STRING=1"
# bench: SIMULATION=1 with SIM_DEEP_SLEEP=1 so loop() ends in deep sleep like the real chip
$BASE -DALLOW_SIM_BATT=1 -DDHT_TYPE=11 -DSIMULATION=1 -DSIM_DEEP_SLEEP=1 -include Arduino.h -c build/PlantCare_fw.cpp -o build/fw_bench.o
# size of the firmware's settings struct, so the harness can restore it to its start values at each boot
cfgsize() { printf '%d' "0x$(nm -S "$1" | awk '$4=="cfg"{print $2}')"; }
$BASE -DALLOW_SIM_BATT=1 -DDHT_TYPE=11 -DSIMULATION=1 -DSIM_DEEP_SLEEP=1 -DHARNESS_BENCH=1 -DCFG_SIZE=$(cfgsize build/fw_bench.o) -c harness.cpp -o build/h_bench.o
g++ build/fw_bench.o build/h_bench.o -Wl,--wrap=time -o harness_bench
# shipping settings: SIMULATION=0, ALLOW_SIM_BATT left at 0 as shipped
$BASE -DALLOW_SIM_BATT=0 -DDHT_TYPE=11 -DSIMULATION=0 -include Arduino.h -c build/PlantCare_fw.cpp -o build/fw_ship.o
$BASE -DALLOW_SIM_BATT=0 -DDHT_TYPE=11 -DSIMULATION=0 -DHARNESS_SHIP=1 -DCFG_SIZE=$(cfgsize build/fw_ship.o) -c harness.cpp -o build/h_ship.o
g++ build/fw_ship.o build/h_ship.o -Wl,--wrap=time -o harness_ship
echo "built ./harness_bench and ./harness_ship"
