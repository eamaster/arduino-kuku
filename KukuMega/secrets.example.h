// =====================================================================
// secrets.example.h  --  Kuku Mega Wi-Fi Emotion Display + Robot
// =====================================================================
// INSTRUCTIONS:
//   1. Copy this file to `secrets.h` in `KukuMega/`.
//   2. Fill in your real Wi-Fi and MQTT settings in `secrets.h`.
//   3. `KukuMega/secrets.h` is gitignored -- NEVER commit `secrets.h`!
// =====================================================================

#pragma once

// ----- Wi-Fi (2.4 GHz only -- ESP8266 does not support 5 GHz) -----
#define WIFI_SSID      "Your_2.4GHz_WiFi_SSID"
#define WIFI_PASSWORD  "Your_WiFi_Password"

// ----- MQTT Broker -----
// Use a credential-protected broker on an isolated LAN. The ESP uses plain TCP.
#define MQTT_HOST      "mqtt.lan"
#define MQTT_PORT      1883
#define MQTT_USER      ""
#define MQTT_PASSWORD  ""

// ----- Device Identity & Session Client ID -----
// Unique device ID used to build all 5 MQTT topics:
//   kuku/<DEVICE_ID>/command
//   kuku/<DEVICE_ID>/status
//   kuku/<DEVICE_ID>/event
//   kuku/<DEVICE_ID>/telemetry
//   kuku/<DEVICE_ID>/health
// Match the identifier configured on your controller.
#define DEVICE_ID      "mega1280-kuku-01"

// MQTT Client ID for the Mega's TCP session on the broker.
// MUST be unique across ALL connected clients (Mega, OpenClaw VPS, Host CLI, MQTTX),
// otherwise the broker disconnects the other client with Code 142 ("Session taken over").
#define MQTT_CLIENT_ID "kuku-mcu-mega1280-kuku-01"
