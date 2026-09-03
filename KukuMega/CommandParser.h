// =====================================================================
// CommandParser.h  —  Kuku Mega Wi-Fi Emotion Display
// Bounded JSON parser for the fixed emotion command schema.
// No ArduinoJson, no String, no dynamic allocation.
// =====================================================================

#pragma once

#include <Arduino.h>
#include "config.h"
#include "DisplayRenderer.h"  // for Emotion enum + emotionFromString

// ── Parsed command structure ──────────────────────────────────────────
struct KukuCommand {
    int     version;             // "v" field
    char    id[32];              // "id" field (request ID)
    Emotion emotion;             // parsed emotion
    uint32_t ttlSeconds;         // "ttl" field, 0 = none
    bool    valid;               // true if successfully parsed and validated
};

// ── Bounded key–value scanner ─────────────────────────────────────────
// Finds the string value of a key in JSON (tolerates whitespace/newlines).
// Returns true and fills outVal[outLen] if found, false otherwise.
static bool findStringVal(const char* json, const char* key,
                          char* outVal, uint8_t outLen) {
    char pat[36];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return false;
    p++; // skip opening quote
    uint8_t i = 0;
    while (*p && *p != '"' && i < outLen - 1) {
        outVal[i++] = *p++;
    }
    outVal[i] = '\0';
    return (i > 0);
}

// Finds the integer value of a key in JSON (tolerates whitespace/newlines).
// Returns true and fills outVal if found.
static bool findIntVal(const char* json, const char* key, int32_t& outVal) {
    char pat[36];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (!isdigit(*p) && *p != '-') return false;
    outVal = (int32_t)atol(p);
    return true;
}

// ── CommandParser class ───────────────────────────────────────────────
class CommandParser {
public:
    // Parse a raw MQTT payload (NOT null-terminated by PubSubClient; length given).
    // Returns a KukuCommand with valid=true on success, valid=false otherwise.
    KukuCommand parse(const uint8_t* payload, unsigned int length) {
        KukuCommand cmd;
        memset(&cmd, 0, sizeof(cmd));
        cmd.valid = false;

        // ── Guard 1: size ──────────────────────────────────────────────
        if (length == 0 || length > CMD_MAX_BYTES) {
#if DEBUG_ENABLED
            Serial.print(F("[CMD] Rejected: payload size="));
            Serial.println(length);
#endif
            return cmd;
        }

        // Copy to null-terminated working buffer.
        char buf[CMD_MAX_BYTES + 1];
        memcpy(buf, payload, length);
        buf[length] = '\0';

        // ── Guard 2: version ──────────────────────────────────────────
        int32_t ver = 0;
        if (!findIntVal(buf, "v", ver) || ver != CMD_VERSION) {
#if DEBUG_ENABLED
            Serial.print(F("[CMD] Rejected: version="));
            Serial.println(ver);
#endif
            return cmd;
        }
        cmd.version = (int)ver;

        // ── Optional: id ──────────────────────────────────────────────
        findStringVal(buf, "id", cmd.id, sizeof(cmd.id));

        // ── Required: emotion ─────────────────────────────────────────
        char emStr[16];
        if (!findStringVal(buf, "emotion", emStr, sizeof(emStr))) {
#if DEBUG_ENABLED
            Serial.println(F("[CMD] Rejected: missing 'emotion' field"));
#endif
            return cmd;
        }
        if (!emotionFromString(emStr, cmd.emotion)) {
#if DEBUG_ENABLED
            Serial.print(F("[CMD] Rejected: unknown emotion="));
            Serial.println(emStr);
#endif
            return cmd;
        }

        // ── Optional: ttl ─────────────────────────────────────────────
        int32_t ttl = 0;
        if (findIntVal(buf, "ttl", ttl) && ttl > 0) {
            cmd.ttlSeconds = (uint32_t)ttl;
        } else {
            cmd.ttlSeconds = TTL_NONE;
        }

        cmd.valid = true;

#if DEBUG_ENABLED
        Serial.print(F("[CMD] Parsed OK: emotion="));
        char emBuf[12];
        strncpy_P(emBuf, emotionToStringP(cmd.emotion), sizeof(emBuf));
        Serial.print(emBuf);
        Serial.print(F(" ttl="));
        Serial.print(cmd.ttlSeconds);
        Serial.print(F(" id="));
        Serial.println(cmd.id);
#endif

        return cmd;
    }
};
