NODE-RED MONITORING

1. Connect the computer to the hub Wi-Fi hotspot.
2. Open PowerShell in the project folder and run node-red.
3. Open http://localhost:1880. Select Menu > Import and choose
   monitoring/plant_monitor_flow.json.
4. In Read hub telemetry, confirm http://192.168.4.1/api/telemetry.
   Use the hub address printed in Serial Monitor if it differs.
5. Select Deploy. Open the Debug sidebar. The flow polls every 5 seconds.
6. Successful polls append timestamped JSON rows to monitoring/telemetry.jsonl.
   Start Node-RED from the project folder so this relative path resolves.
   For a new recording, stop polling and select a new output filename in
   Append telemetry JSONL before deploying.

The hub and node run the watering control. Node-RED reads and records status.
