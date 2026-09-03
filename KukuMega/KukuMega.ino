// =====================================================================
// KukuMega.ino  —  Kuku Wi-Fi Emotion Display
// Board: Arduino Mega or Mega 2560, Processor: ATmega1280
//
// Libraries (install via Arduino Library Manager):
//   • Adafruit GFX Library         (Adafruit)
//   • Adafruit PCD8544 Nokia 5110 LCD library  (Adafruit)
//   • WiFiEspAT                    (jandrassy)
//   • PubSubClient                 (knolleary)
//
// Required files in same sketch folder:
//   config.h           — hardware/timing constants
//   secrets.h          — Wi-Fi & MQTT credentials  (NOT committed to git)
//   secrets.example.h  — template for secrets.h
//   DisplayRenderer.h  — Nokia 5110 face graphics
//   CommandParser.h    — bounded JSON command parser
//   StateManager.h     — emotion & TTL state
//   WiFiMqttManager.h  — WiFiEspAT + PubSubClient reconnection manager
//
// WIRING SUMMARY
// ─────────────────────────────────────────────────────────────────────
// ESP-01 ←→ Mega:
//   ESP VCC    ← MB102 3.3V
//   ESP GND    → Common GND
//   ESP CH_PD  ← 3.3V via 10k
//   ESP RST    ← 3.3V via 10k
//   ESP GPIO0  ← 3.3V via 10k  (normal boot)
//   ESP GPIO2  ← 3.3V via 10k  (normal boot)
//   ESP TXD    → Mega D17 (RX2) direct
//   ESP RXD    ← Mega D16 (TX2) via 1k/2.2k divider  (5V→3.3V)
//   220µF cap  across ESP 3.3V/GND (positive → 3.3V)
//
// Nokia 5110 ←→ Mega (each signal through independent 1k/2.2k divider):
//   LCD RST  ← D22   LCD CE  ← D23   LCD DC ← D24
//   LCD DIN  ← D25   LCD CLK ← D26
//   LCD VCC  ← MB102 3.3V    LCD GND → Common GND
//   LCD BL   ← MB102 3.3V via 330Ω (optional)
//
// See config.h for pin #defines and timing constants.
// =====================================================================

#include <Arduino.h>
#include "config.h"
#include "secrets.h"          // <-- copy secrets.example.h → secrets.h and fill in

#include "DisplayRenderer.h"
#include "CommandParser.h"
#include "StateManager.h"
#include "WiFiMqttManager.h"

// ── Global objects ────────────────────────────────────────────────────
DisplayRenderer  display;
CommandParser    parser;
StateManager     state;
WiFiMqttManager  net;

// ── Timing ────────────────────────────────────────────────────────────
static uint32_t lastMqttLoop     = 0;
static uint32_t lastConnDotUpdate = 0;
static bool     lastConnDotState  = false;

// ── MQTT message callback (called by PubSubClient from net.loop()) ────
void onMqttMessage(char* topic, uint8_t* payload, unsigned int length) {
#if DEBUG_ENABLED
    Serial.print(F("[MSG] Topic: "));
    Serial.println(topic);
#endif

    // Verify this is the command topic we subscribed to.
    if (strncmp(topic, net.getTopicCmd(), TOPIC_BUF_LEN) != 0) {
#if DEBUG_ENABLED
        Serial.println(F("[MSG] Ignored: unknown topic"));
#endif
        return;
    }

    // Parse the command.
    KukuCommand cmd = parser.parse(payload, length);
    if (!cmd.valid) {
#if DEBUG_ENABLED
        Serial.println(F("[MSG] Rejected: invalid command"));
#endif
        return;
    }

    // Apply the new emotion (StateManager handles TTL and display state).
    bool changed = state.applyEmotion(cmd.emotion, cmd.ttlSeconds);

    // Redraw even if not changed (idempotent — server may resend retained).
    display.drawEmotion(state.displayEmotion());
    display.setConnectedDot(true);

    // Publish acknowledgement event.
    char ackBuf[80];
    char emBuf[16];
    strncpy_P(emBuf, emotionToStringP(cmd.emotion), sizeof(emBuf));
    snprintf(ackBuf, sizeof(ackBuf),
             "{\"v\":1,\"id\":\"%s\",\"ok\":true,\"emotion\":\"%s\"}",
             cmd.id, emBuf);
    net.publishEvent(ackBuf);

#if DEBUG_ENABLED
    if (changed) {
        Serial.print(F("[MSG] Emotion changed → "));
        Serial.println(emBuf);
    } else {
        Serial.println(F("[MSG] Emotion confirmed (no change)"));
    }
#endif
}

// ── setup() ──────────────────────────────────────────────────────────
void setup() {
#if DEBUG_ENABLED
    Serial.begin(PC_BAUD);
    // Brief wait for USB serial monitor on fresh boot. Skip in production.
    delay(1500);
    Serial.println(F("\n[BOOT] Kuku Mega Wi-Fi Emotion Display"));
    Serial.println(F("[BOOT] config.h: compiled OK"));
    Serial.print(F("[BOOT] Device ID: "));
    Serial.println(F(DEVICE_ID));
#endif

    // Initialise hardware Serial2 for ESP-01.
    Serial2.begin(ESP_BAUD);
    // Give ESP-01 time to boot fully (matches MegaESP_Diagnostic proven timing).
    delay(3000);
    // Drain any ESP boot garbage before WiFiEspAT takes over.
    while (Serial2.available()) Serial2.read();

    // Bring up LCD and show splash / neutral face.
    display.begin();
    display.drawEmotion(Emotion::NEUTRAL);
    display.setConnectedDot(false);

    // Initialise WiFi + MQTT manager (non-blocking; connection happens in loop()).
    net.begin();

#if DEBUG_ENABLED
    Serial.println(F("[BOOT] Setup complete. Entering loop."));
#endif
}

// ── loop() ───────────────────────────────────────────────────────────
void loop() {
    uint32_t now = millis();

    // ── Drive the WiFi/MQTT state machine ────────────────────────────
    net.loop();

    // ── PubSubClient needs frequent loop() calls ──────────────────────
    if (now - lastMqttLoop >= MQTT_LOOP_INTERVAL_MS) {
        lastMqttLoop = now;
        // net.loop() already calls mqttClient.loop() internally when connected.
        // This interval is intentionally short to maintain keepalive.
    }

    // ── Notify StateManager of connection status changes ─────────────
    {
        static bool prevConnected = false;
        bool nowConnected = net.isMqttConnected();
        if (nowConnected && !prevConnected) {
            state.onMqttConnected();
            display.drawEmotion(state.displayEmotion());
            display.setConnectedDot(true);
        } else if (!nowConnected && prevConnected) {
            state.onMqttDisconnected();
        }
        prevConnected = nowConnected;
    }

    // ── StateManager tick (TTL expiry, offline display delay) ─────────
    if (state.update()) {
        display.drawEmotion(state.displayEmotion());
        display.setConnectedDot(net.isMqttConnected());
    }

    // ── Update the connection dot indicator every 2s ──────────────────
    if (now - lastConnDotUpdate >= 2000UL) {
        lastConnDotUpdate = now;
        bool conn = net.isMqttConnected();
        if (conn != lastConnDotState) {
            lastConnDotState = conn;
            display.setConnectedDot(conn);
        }
    }
}
