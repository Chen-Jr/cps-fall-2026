# PC simulation of the firmware

This compiles the real `../firmware/PlantCare/PlantCare.ino` (v0.4.5) for a PC and runs it against a simple model of the pot: soil water with a 90 s lag before the sensor sees it, about 250 mL a day lost to the plant and evaporation, drainage back to the tank, a 20 mL/s pump, the float switch (empty below 500 mL) and an INA219. The firmware's serial output, MQTT messages and pump commands are saved for each scenario.

Needs Linux or WSL with g++, Python 3 with matplotlib, and ffmpeg for the video:

    ./build.sh ../firmware/PlantCare/PlantCare.ino <path to ArduinoJson 7>/src
    mkdir -p results
    for s in 1 2 3 4 5 6 7; do ./plantsim $s results; done
    python3 analyze.py results      # checks, figures and results/summary.md
    python3 make_video.py results   # results/scenario1_scope.mp4

The scenarios are: dry start (36 h), wet start (12 h), small tank (6 h), sensor out of the soil (3 h), low battery at 3.35 V (6 h), daily limit 0 mL (3 h), and power cuts at 1.5 h and 11 h after a no_rise fault (12 h). All 7 pass.

`sim.cpp` has the virtual clock, the pot model and the scenarios. `stubs/` has small stand-ins for the Arduino and ESP32 libraries. The `secrets.h` here is only for the simulation and has no real logins. The DHT11, real Wi-Fi and battery discharge aren't simulated.
