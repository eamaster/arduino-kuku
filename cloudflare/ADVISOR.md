# Kuku advisory mode

The standalone kuku-advisor Worker can run with the browser closed and the VPS offline. The existing controller, Telegram and OpenClaw are optional. AUTO remains a local operator choice. Removing power from the network must never be used as a motor stop.

Once per minute the Worker listens for two consecutive live AUTO drive samples for up to 14 seconds. Only the two front distances go to Workers AI. The model selects a short expression and may request earlier scanning. Closing distances also trigger caution locally in the Worker. The Mega checks the current sample, its age, state and ground sensors. Caution raises the scan threshold from US_OBSTACLE_CM to US_CLEAR_CM for NAV_CAUTION_MS. The Worker cannot choose speed, direction or drive duration through the model output.

The LCD and D22 use the existing emotion sequencer. Happy rises, thinking repeats two notes, surprised chirps and sad falls. Local warnings take priority. No recorded voice is required. During an outage, the Mega continues running its local state machine. Blocking AT writes, reconnects and servo sweeps can still delay processing. There is no wheel encoder to confirm physical progress.

## Commissioning

1. Use an authenticated broker independent of the VPS. Give the advisor read access only to kuku/DEVICE_ID/telemetry and publish access only to kuku/DEVICE_ID/command. Disable retained commands, clear any old ones and give each client separate credentials. The ESP-AT firmware uses plain TCP. Keep that link on a trusted isolated network behind a TLS bridge. Never send passwords over public MQTT. Keep other automation from competing for control.
2. Build the updated sketch with local secrets and the repository's Arduino dependencies. With motor power disconnected, verify the reported sample increments and Query Status returns the same id on the event topic. The dashboard expects WSS, device ID and session credentials in Settings. A successful subscription alone does not prove the Mega is reachable.
3. From cloudflare/worker run the following for the dedicated Worker. The final command activates the cron. AI consumption depends on how often AUTO is driving. Remove the trigger to disable inference.

```sh
for key in DEVICE_ID MQTT_WSS_URL MQTT_USER MQTT_PASSWORD; do
  npx wrangler secret put "$key" --config wrangler.advisor.toml
done
npx wrangler deploy --config wrangler.advisor.toml
```

4. With wheels raised and a physical power cutoff available, check stop, cliff response, lost echo, three failed recoveries followed by OFF, manual expiry and loss of Wi-Fi. Test a VPS outage separately. Confirm an accepted ai- event on the dashboard and check the matching LCD and tone. Measure worst-case stopping delay before floor operation.

## Local checks from the repository root

```sh
node --test tests/kuku.mjs
g++ -std=c++11 -Wall -Werror tests/navigation.cpp -o /tmp/kuku-nav && /tmp/kuku-nav
arduino-cli compile --fqbn arduino:avr:mega:cpu=atmega1280 KukuMega
```
