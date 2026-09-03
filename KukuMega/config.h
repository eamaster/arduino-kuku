// =====================================================================
// config.h  —  Kuku Mega Wi-Fi Emotion Display
// Non-secret hardware and application configuration.
// Edit values here. Do NOT put credentials here.
// =====================================================================

#pragma once

// ─── Debug ───────────────────────────────────────────────────────────
// Set to 1 to enable verbose Serial debug output (USB serial must be open).
// Set to 0 for production/standalone operation.
#define DEBUG_ENABLED  0

// ─── Serial Ports ────────────────────────────────────────────────────
#define PC_BAUD    115200   // USB debug serial (Serial)
#define ESP_BAUD   115200   // ESP-01 hardware serial (Serial2 = pins 16/17)

// ─── LCD Pin Assignments (Nokia 5110 / PCD8544) ───────────────────────
// Constructor order: Adafruit_PCD8544(CLK, DIN, DC, CE, RST)
#define LCD_CLK    26
#define LCD_DIN    25
#define LCD_DC     24
#define LCD_CE     23
#define LCD_RST    22

// LCD contrast (45–65 typical, adjust if display is too dark or blank)
#define LCD_CONTRAST  55

// ─── MQTT Topics ─────────────────────────────────────────────────────
// All topics are generated from DEVICE_ID at runtime (see KukuMega.ino).
// Prefix only — device ID is appended in code.
#define MQTT_TOPIC_PREFIX  "kuku"
// Resulting topics:
//   kuku/<DEVICE_ID>/command   — subscribe (receive emotion commands)
//   kuku/<DEVICE_ID>/status    — publish retained (online / offline)
//   kuku/<DEVICE_ID>/event     — publish (acknowledgements)

// ─── MQTT Settings ───────────────────────────────────────────────────
// PubSubClient packet buffer — must fit the largest expected incoming payload.
// Max command payload = 160 bytes + MQTT framing overhead (~30 bytes).
// 256 bytes is sufficient and AVR-safe.
#define MQTT_PACKET_SIZE   256

// MQTT keepalive interval in seconds.
#define MQTT_KEEPALIVE_S   30

// ─── Wi-Fi / MQTT Reconnection ───────────────────────────────────────
// Initial reconnect backoff in milliseconds.
#define RECONNECT_BASE_MS      2000UL
// Maximum reconnect backoff in milliseconds (cap at 60 s).
#define RECONNECT_MAX_MS      60000UL
// After this many milliseconds without MQTT, switch display to OFFLINE.
#define OFFLINE_DISPLAY_DELAY_MS  60000UL

// ─── Command Validation ──────────────────────────────────────────────
// Maximum accepted payload size in bytes (reject larger).
#define CMD_MAX_BYTES    160
// Supported protocol version.
#define CMD_VERSION      1

// ─── TTL ─────────────────────────────────────────────────────────────
// If a command includes "ttl" (seconds), revert to neutral after expiry.
// 0 means no TTL.
#define TTL_NONE   0

// ─── Timing ──────────────────────────────────────────────────────────
// How often to call mqttClient.loop() in milliseconds.
#define MQTT_LOOP_INTERVAL_MS  100UL
