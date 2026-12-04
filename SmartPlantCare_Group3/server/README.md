# PlantCare server (Node-RED)

One Node-RED program does everything: the MQTT broker (Aedes, built in), a SQLite database (`plantcare.db`) and the dashboard. The real one runs on a laptop that stays on and shares the Wi-Fi with the pot (see "Running it on a laptop" below).

The dashboard has four pages: Live (gauges, status, 24 h chart, clear-fault button), Trends, Events (alerts, waterings, settings changes, CSV download) and Settings. It shows an offline alert if the pot hasn't sent anything for 45 minutes. CSV export: `http://localhost:1880/plantcare/export.csv?days=30`.

## Running it on a laptop

Install Node.js 22 LTS, copy the `server` folder somewhere without spaces in the path, open a terminal there and run:

```
npm install
npm start
```

`npm install` downloads about 150 MB the first time. Newer npm versions block install scripts, so the database module may not get built; Node-RED then logs "Could not locate the bindings file" and "Waiting for missing types: sqlite", and the dashboard doesn't load. Fix it with `cd node_modules/sqlite3`, `npm run install`, then go back and `npm start`. Then open `http://localhost:1880/dashboard` (the flow editor is at `http://localhost:1880/`). On a phone on the same Wi-Fi use `http://<laptop IP>:1880/dashboard`.

On Windows, allow Node.js through the firewall on private networks when it asks, and set the Wi-Fi network profile to Private, otherwise the pot can't reach the broker. To point the pot at the laptop, put the laptop's IP (from `ipconfig`) in `secrets.h` as `MQTT_HOST`. The laptop has to stay awake and plugged in while you want data (turn off sleep and set the lid to do nothing), and its address must not change: set a fixed address or a DHCP reservation for it in the router, or the pot will stop finding it. On Linux with a firewall (for example ufw) allow ports 1880 and 1883 (`sudo ufw allow 1880/tcp` and `sudo ufw allow 1883/tcp`).

In `secrets.h` use `MQTT_PORT 1883`, empty `MQTT_USER` and `MQTT_PASS`, and `USE_TLS 0`. Copy `plantcare.db` to the group's shared folder at least once a day as a backup.

In laptop mode the broker and the dashboard have no password and nothing is encrypted, which is fine at home or on a phone hotspot but not on a public or campus network. Anyone on the same Wi-Fi can open the dashboard and send settings to the pot, so use a private network. (The secured version, `npm run build:cloud`, adds logins and TLS on port 8883; we did not use it.)

## Testing without the pot

```
npm run sim:history     # 48 h of fake history, then exits
npm run sim             # a fake pot that wakes every 20 s
```

Run these in a second terminal while the server is running. Options are at the top of `sim/pot-sim.js`. The dashboard only shows pot01, so the fake pot uses pot01 by default; run `npm run fresh-start` afterwards (see below) to clear the test data. With `--plant sim01` the data stays out of pot01 but doesn't show on the dashboard.

## Before a real run starts

Clear the test readings:

```
npm run fresh-start
```

(stop the server first and start it again afterwards). It saves a full copy in `archive/` and only clears pot01's readings. Then press Send to pot once on the Settings page so the calibrated settings go out again.

## Settings

Pressing Send to pot saves the settings and publishes them as a retained MQTT message, so the pot picks them up at its next wake (within 15 min). The form refuses settings that don't make sense, like a target below the dry threshold. A daily limit of 0 mL turns watering off.

The Settings page also has a battery override (only works with firmware built with `ALLOW_SIM_BATT 1`) and a checkbox for the offline buffer, which we leave off.

## Analysis

Hand measurements (refills, pump calibration, USB backup in/out) go in the shared lab log, made from `lab/lab_log_template.xlsx`. Download it as `lab_log.csv`, put it next to `plantcare.db`, then:

```
pip install pandas matplotlib tabulate openpyxl
python tools/analyze.py --db plantcare.db --lab lab_log.csv --plant pot01 --start "2026-11-30 18:00" --out results-pot01
```

with the real start time. `results-pot01/summary.md` has the numbers and the figures are next to it (moisture with waterings, dry-down rate, water per day, battery, energy).

## Files

| File | What it is |
|---|---|
| `flows.json` | the Node-RED flow, built by `tools/build-flows.js` (`npm run build`) |
| `settings.js` | Node-RED settings (`PLANT_ID` and `OFFLINE_MIN` can be set as environment variables) |
| `sim/pot-sim.js` | fake pot for testing |
| `tools/analyze.py` | report figures and tables |
| `tools/archive-db.js` | `npm run fresh-start` |
| `tools/e2e-test.js`, `tools/screenshots.js` | browser test of the dashboard and screenshots (need `npm install playwright` and `npx playwright install chromium`) |
| `lab/lab_log_template.xlsx` | lab log template |

## MQTT topics

| Topic | Direction | Content |
|---|---|---|
| `plants/<id>/telemetry` | pot to server | readings every wake (moisture, battery, air, reservoir, water given, wake current) |
| `plants/<id>/state` | pot to server, retained | water today, last watering, faults, lockout, firmware version |
| `plants/<id>/alert` | pot to server | e.g. `reservoir_empty`, `low_battery`, `no_rise`, `daily_cap_reached`, `sensor_fault:<sensor>` |
| `plants/<id>/config` | server to pot, retained | settings |
| `plants/<id>/cmd` | server to pot | `{"clear_fault": true}` or `{"sim_batt_v": 3.3}` |
