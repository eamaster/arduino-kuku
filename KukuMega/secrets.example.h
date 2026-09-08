// =====================================================================
// secrets.example.h  —  Kuku Mega Wi-Fi Emotion Display
// =====================================================================
// INSTRUCTIONS:
//   1. Copy this file to secrets.h in the same folder.
//   2. Fill in your real credentials in secrets.h.
//   3. Add secrets.h to .gitignore — NEVER commit secrets.h to git.
//      Add this line to .gitignore:  KukuMega/secrets.h
//
// This file (secrets.example.h) is safe to commit as a template.
// =====================================================================

#pragma once

// ----- Wi-Fi -----
// Your 2.4 GHz Wi-Fi SSID (network name).
#define WIFI_SSID     "Your_WiFi_SSID_Here"

// Your Wi-Fi password.
#define WIFI_PASSWORD "Your_WiFi_Password_Here"

// ----- MQTT Broker -----
// Hostname or IP address of your MQTT broker (e.g. "mqtt.example.com" or "192.168.1.100").
// Do NOT use a raw IP if DHCP can change it; use a hostname or reserve the DHCP lease.
#define MQTT_HOST     "mqtt.example.com"

// MQTT broker port. Default is 1883 (unencrypted). ESP-AT does not support TLS easily.
#define MQTT_PORT     1883

// MQTT client username. Leave empty string "" if the broker allows anonymous access.
#define MQTT_USER     "kuku_device"

// MQTT client password. Leave empty string "" if no password is needed.
#define MQTT_PASSWORD "your_mqtt_password"

// ----- Device Identity -----
// Unique device ID. Used to build MQTT topics: kuku/<DEVICE_ID>/command, /status, /event.
// Use only lowercase letters, digits, and hyphens.
#define DEVICE_ID     "mega1280-kuku-01"

// MQTT Client ID for the Mega session on the broker.
// MUST be different from any MQTTX / bridge Client ID, or you get error 142
// (Session taken over). Topics still use DEVICE_ID above.
#define MQTT_CLIENT_ID "kuku-mcu-mega1280-kuku-01"
