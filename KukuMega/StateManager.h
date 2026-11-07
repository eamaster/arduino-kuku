// =====================================================================
// StateManager.h  —  Kuku Mega Wi-Fi Emotion Display
// Manages current emotion, TTL expiry, and offline transition timing.
// =====================================================================

#pragma once

#include <Arduino.h>
#include "config.h"
#include "DisplayRenderer.h"

class StateManager {
public:
    StateManager()
        : currentEmotion(Emotion::NEUTRAL),
          lastEmotion(Emotion::NEUTRAL),
          ttlExpireMs(0),
          hasTtl(false),
          mqttLostMs(0),
          mqttConnected(false),
          displayingOffline(false)
    {}

    // Call when a valid emotion command is received.
    // Returns true if the emotion actually changed.
    bool applyEmotion(Emotion e, uint32_t ttlSeconds) {
        bool changed = (e != currentEmotion);
        lastEmotion    = currentEmotion;
        currentEmotion = e;
        displayingOffline = false;

        if (ttlSeconds > 0) {
            hasTtl       = true;
            ttlExpireMs  = millis() + ttlSeconds * 1000UL;
        } else {
            hasTtl      = false;
            ttlExpireMs = 0;
        }
        return changed;
    }

    // Call from loop(). Returns true if display should be refreshed.
    bool update() {
        bool needsRefresh = false;

        // ── TTL expiry ────────────────────────────────────────────────
        if (hasTtl && (millis() >= ttlExpireMs)) {
            hasTtl = false;
            ttlExpireMs = 0;
            if (currentEmotion != Emotion::NEUTRAL) {
                currentEmotion = Emotion::NEUTRAL;
                needsRefresh   = true;
#if DEBUG_ENABLED
                Serial.println(F("[STATE] TTL expired: reverting to neutral"));
#endif
            }
        }

        // ── Offline display delay ─────────────────────────────────────
        if (!mqttConnected && !displayingOffline) {
            if (millis() - mqttLostMs >= OFFLINE_DISPLAY_DELAY_MS) {
                displayingOffline = true;
                needsRefresh = true;
#if DEBUG_ENABLED
                Serial.println(F("[STATE] Prolonged disconnect: showing OFFLINE"));
#endif
            }
        }

        return needsRefresh;
    }

    // Notify that MQTT connection was established.
    void onMqttConnected() {
        mqttConnected     = true;
        displayingOffline = false;
        mqttLostMs        = 0;
    }

    // Notify that MQTT connection was lost.
    void onMqttDisconnected() {
        if (mqttConnected) {
            mqttConnected = false;
            mqttLostMs    = millis();
        }
    }

    // The emotion to currently display (may be OFFLINE during prolonged disconnect).
    Emotion displayEmotion() const {
        if (displayingOffline) return Emotion::OFFLINE;
        return currentEmotion;
    }

    Emotion getCurrentEmotion()  const { return currentEmotion; }
    bool    isOnline()           const { return mqttConnected; }
    bool    hasActiveTtl()       const { return hasTtl; }
    bool    isDisplayingOffline() const { return displayingOffline; }

private:
    Emotion  currentEmotion;
    Emotion  lastEmotion;
    uint32_t ttlExpireMs;
    bool     hasTtl;
    uint32_t mqttLostMs;
    bool     mqttConnected;
    bool     displayingOffline;
};
