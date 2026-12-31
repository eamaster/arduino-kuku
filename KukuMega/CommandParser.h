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
// Command type: emotion (default), temp request, or buzzer beep.
enum class CmdType : uint8_t { EMOTION = 0, TEMP = 1, BUZZ = 2, ALERT = 3, LIGHT = 4, AUTOSLEEP = 5, SCAN = 6, SCANREPORT = 7, HEALTH = 8, WIFISCAN = 9, SAY = 10, IR = 11, ROBOT = 12, WIFI = 13 };

struct KukuCommand {
    int     version;             // "v" field
    CmdType type;                // "cmd" field ("temp"/"buzz"), absent = emotion
    uint16_t freq;               // buzz: Hz (clamped 50..10000)
    uint16_t ms;                 // buzz: duration ms (clamped 10..3000)
    int16_t alertC;              // alert: threshold C (clamped 0..100)
    bool    on;                  // autosleep: enable flag
    int8_t  irOn;                // ir: -1 unchanged, 0/1
    int8_t  irSens;              // ir: -1 unchanged, 1..6
    int8_t  irReact;             // ir: -1 unchanged, 0/1
    int8_t  robotOn;             // robot: -1 status/unset, 0/1 set on (compat)
    int8_t  robotMode;           // -1 unset, 0 off, 1 auto, 2 manual
    char    robotAction[8];      // fwd|back|left|right|stop|scan|span|center|status
    int16_t robotSpeed;          // -1 unset, 0..255
    uint16_t robotMs;            // timed move ms; 0 = until stop / default turns
    int8_t  pct;                 // autosleep: dark threshold %, -1 = unchanged
    uint16_t secs;               // scan: duration seconds (5..600)
    char    test[10];            // health: optional "test" (hang|nrf|lm35|ldr|espreset)
    char    text[49];            // say: speech text (sanitised by the renderer)
    char    wifiSsid[33];        // wifi: target SSID (max 32 chars)
    char    wifiPass[65];        // wifi: target passphrase (max 64 chars, "" for open)
    bool    wifiReset;           // wifi: reset=true reverts to compile-time AP
    char    id[32];              // "id" field (request ID)
    uint16_t sampleId;
    bool    cautious;
    bool    tempHasActual;       // temp: calibrate offset to actualDeci
    bool    tempHasOffset;       // temp: set explicit offsetDeci
    bool    tempReset;           // temp: reset calibration offset to 0
    int16_t tempValDeci;         // temp: value in 0.1 C units
    Emotion emotion;             // parsed emotion
    uint32_t ttlSeconds;         // "ttl" field, 0 = none
    bool    valid;               // true if successfully parsed and validated
};

// ── Bounded key–value scanner ─────────────────────────────────────────
// Finds the string value of a key in JSON (tolerates whitespace/newlines).
// Returns true and fills outVal[outLen] if found, false otherwise.
static bool findStringVal(const char* json, const char* key,
                          char* outVal, uint8_t outLen, bool allowEmpty = false) {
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
    return (i > 0 || allowEmpty);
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

// Parses a JSON number (integer or decimal) into tenth-units (e.g. -4.5 -> -45, 24 -> 240).
static bool findDeciVal(const char* json, const char* key, int16_t& outDeci) {
    char pat[36];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    bool neg = false;
    if (*p == '-') { neg = true; p++; }
    else if (*p == '+') { p++; }
    if (!isdigit(*p)) return false;
    int32_t whole = 0;
    while (isdigit(*p) && whole < 1000) {
        whole = whole * 10 + (*p - '0');
        p++;
    }
    int32_t frac = 0;
    if (*p == '.') {
        p++;
        if (isdigit(*p)) {
            frac = *p - '0';
            p++;
            // Round half-up on hundredths digit
            if (isdigit(*p) && *p >= '5') frac++;
        }
    }
    int32_t deci = whole * 10 + frac;
    if (neg) deci = -deci;
    if (deci < -32000) deci = -32000;
    if (deci > 32000) deci = 32000;
    outDeci = (int16_t)deci;
    return true;
}

// Finds a JSON boolean (true/false). Returns true if found.
static bool findBoolVal(const char* json, const char* key, bool& outVal) {
    char pat[36];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (strncmp_P(p, PSTR("true"), 4) == 0)  { outVal = true;  return true; }
    if (strncmp_P(p, PSTR("false"), 5) == 0) { outVal = false; return true; }
    return false;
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

        // -- Optional: cmd (non-emotion commands) --------------------------
        char cmdStr[12];
        if (findStringVal(buf, "cmd", cmdStr, sizeof(cmdStr))) {
            if (strcmp_P(cmdStr, PSTR("temp")) == 0) {
                int32_t iv = 0;
                int16_t dv = 0;
                findBoolVal(buf, "reset", cmd.tempReset);
                if (findIntVal(buf, "actualDeci", iv)) {
                    if (iv < -100) iv = -100;
                    if (iv > 600) iv = 600;
                    cmd.tempHasActual = true;
                    cmd.tempValDeci = (int16_t)iv;
                } else if (findDeciVal(buf, "actual", dv)) {
                    if (dv < -100) dv = -100;
                    if (dv > 600) dv = 600;
                    cmd.tempHasActual = true;
                    cmd.tempValDeci = dv;
                } else if (findIntVal(buf, "offsetDeci", iv)) {
                    if (iv < TEMP_CAL_DECI_MIN) iv = TEMP_CAL_DECI_MIN;
                    if (iv > TEMP_CAL_DECI_MAX) iv = TEMP_CAL_DECI_MAX;
                    cmd.tempHasOffset = true;
                    cmd.tempValDeci = (int16_t)iv;
                } else if (findDeciVal(buf, "offset", dv)) {
                    if (dv < TEMP_CAL_DECI_MIN) dv = TEMP_CAL_DECI_MIN;
                    if (dv > TEMP_CAL_DECI_MAX) dv = TEMP_CAL_DECI_MAX;
                    cmd.tempHasOffset = true;
                    cmd.tempValDeci = dv;
                }
                cmd.type  = CmdType::TEMP;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("buzz")) == 0) {
                int32_t f = 2000, d = 200;
                findIntVal(buf, "freq", f);
                findIntVal(buf, "ms", d);
                if (f < 50) f = 50;
                if (f > 10000) f = 10000;
                if (d < 10) d = 10;
                if (d > 3000) d = 3000;
                cmd.type  = CmdType::BUZZ;
                cmd.freq  = (uint16_t)f;
                cmd.ms    = (uint16_t)d;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("scan")) == 0) {
                if (!findBoolVal(buf, "on", cmd.on)) return cmd;   // required
                int32_t s = SCAN_DEFAULT_S;
                findIntVal(buf, "secs", s);
                if (s < 5) s = 5;
                if (s > 600) s = 600;
                cmd.type  = CmdType::SCAN;
                cmd.secs  = (uint16_t)s;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("scanreport")) == 0) {
                cmd.type  = CmdType::SCANREPORT;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("say")) == 0) {
                if (!findStringVal(buf, "text", cmd.text, sizeof(cmd.text))) return cmd;
                int32_t s = 10;
                findIntVal(buf, "secs", s);
                if (s < 2) s = 2;
                if (s > 120) s = 120;
                cmd.secs  = (uint16_t)s;
                cmd.type  = CmdType::SAY;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("wifiscan")) == 0) {
                cmd.type  = CmdType::WIFISCAN;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("wifi")) == 0) {
                cmd.type = CmdType::WIFI;
                bool doReset = false;
                if (findBoolVal(buf, "reset", doReset) && doReset) {
                    cmd.wifiReset = true;
                    cmd.valid = true;
                    return cmd;
                }
                if (!findStringVal(buf, "ssid", cmd.wifiSsid, sizeof(cmd.wifiSsid))) {
                    return cmd;
                }
                findStringVal(buf, "pass", cmd.wifiPass, sizeof(cmd.wifiPass), true);
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("health")) == 0) {
                findStringVal(buf, "test", cmd.test, sizeof(cmd.test));
                cmd.type  = CmdType::HEALTH;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("light")) == 0) {
                cmd.type  = CmdType::LIGHT;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("ir")) == 0) {
                bool b; int32_t v;
                cmd.irOn = cmd.irSens = cmd.irReact = -1;
                if (findBoolVal(buf, "on", b)) cmd.irOn = b ? 1 : 0;
                if (findBoolVal(buf, "react", b)) cmd.irReact = b ? 1 : 0;
                if (findIntVal(buf, "sens", v)) cmd.irSens = (int8_t)(v < 1 ? 1 : (v > 6 ? 6 : v));
                cmd.test[0] = 0; findStringVal(buf, "test", cmd.test, sizeof(cmd.test));
                cmd.secs = 10; if (findIntVal(buf, "secs", v)) cmd.secs = (uint16_t)(v < 1 ? 1 : (v > 120 ? 120 : v));
                cmd.type  = CmdType::IR;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("autosleep")) == 0) {
                if (!findBoolVal(buf, "on", cmd.on)) return cmd;   // required
                int32_t p = -1;
                if (findIntVal(buf, "pct", p)) {
                    if (p < 1) p = 1;
                    if (p > 90) p = 90;
                }
                cmd.type  = CmdType::AUTOSLEEP;
                cmd.pct   = (int8_t)p;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("robot")) == 0) {
                cmd.robotOn = -1;
                cmd.robotMode = -1;
                cmd.robotSpeed = -1;
                cmd.robotMs = 0;
                cmd.robotAction[0] = 0;
                if (findBoolVal(buf, "on", cmd.on)) cmd.robotOn = cmd.on ? 1 : 0;
                char modeStr[10];
                if (findStringVal(buf, "mode", modeStr, sizeof(modeStr))) {
                    if (!strcmp(modeStr, "off")) cmd.robotMode = 0;
                    else if (!strcmp(modeStr, "auto")) cmd.robotMode = 1;
                    else if (!strcmp(modeStr, "manual")) cmd.robotMode = 2;
                }
                findStringVal(buf, "action", cmd.robotAction, sizeof(cmd.robotAction));
                int32_t sp = -1, dms = 0;
                if (findIntVal(buf, "speed", sp)) {
                    if (sp < 0) sp = 0;
                    if (sp > 255) sp = 255;
                    cmd.robotSpeed = (int16_t)sp;
                }
                if (findIntVal(buf, "ms", dms)) {
                    if (dms < 0) dms = 0;
                    if (dms > 60000) dms = 60000;
                    cmd.robotMs = (uint16_t)dms;
                }
                cmd.type  = CmdType::ROBOT;
                cmd.valid = true;
                return cmd;
            }
            if (strcmp_P(cmdStr, PSTR("alert")) == 0) {
                int32_t a = 0;
                if (!findIntVal(buf, "tempC", a)) return cmd;   // required
                if (a < 0) a = 0;
                if (a > 100) a = 100;
                cmd.type   = CmdType::ALERT;
                cmd.alertC = (int16_t)a;
                cmd.valid  = true;
                return cmd;
            }
#if DEBUG_ENABLED
            Serial.print(F("[CMD] Rejected: unknown cmd="));
            Serial.println(cmdStr);
#endif
            return cmd;
        }
        cmd.type = CmdType::EMOTION;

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
        int32_t sample = 0;
        if (findIntVal(buf, "sample", sample) && sample > 0 && sample <= 65535) {
            cmd.sampleId = (uint16_t)sample;
            findBoolVal(buf, "cautious", cmd.cautious);
        }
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
