#!/bin/sh
# builds the PC sim. needs g++ and ArduinoJson 7
# ./build.sh <PlantCare.ino> <ArduinoJson/src>
set -e
FW=${1:-../firmware/PlantCare/PlantCare.ino}
AJ=${2:-./ArduinoJson/src}
[ "$FW" -ef PlantCare_fw.cpp ] || cp "$FW" PlantCare_fw.cpp
CXX="g++ -std=gnu++17 -O1 -w -I. -Istubs -I$AJ -DARDUINOJSON_ENABLE_ARDUINO_STRING=1 -DARDUINOJSON_ENABLE_STD_STRING=1"
$CXX -include Arduino.h -c PlantCare_fw.cpp -o fw.o
$CXX -c sim.cpp -o sim.o
g++ fw.o sim.o -Wl,--wrap=time -o plantsim
echo "built ./plantsim"
