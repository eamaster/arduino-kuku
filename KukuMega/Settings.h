// =====================================================================
// Settings.h - Kuku Mega: runtime settings persisted in EEPROM.
// Layout @ EEPROM_SETTINGS_ADDR: magic(2) ver(1) payload(n) crc8(1).
// Writes use EEPROM.update() (byte-compare) and only when a value really
// changed, so the 100k-cycle cells see a write only on real user changes.
// =====================================================================
#pragma once
#include <Arduino.h>
#include <EEPROM.h>

#define EEPROM_SETTINGS_ADDR  0x10
#define SETTINGS_MAGIC        0x4B55      // "KU"
#define SETTINGS_VERSION      3     // v3: ground-IR; force irReact=0 (no laugh)

struct KukuSettings {
    int8_t  alertC;          // temperature alert threshold, C (0..100)
    uint8_t autoSleepOn;     // 0/1
    uint8_t autoSleepPct;    // dark threshold %, 1..90
    uint8_t chimeOn;         // reserved (1)
    // v2
    uint8_t irOn;            // 0/1 proximity sensor enabled
    uint8_t irSens;          // 1..6 (lower = more sensitive)
    uint8_t irReact;         // 0/1 optional cliff-edge face (NOT floor laugh)
};
static const uint8_t SETTINGS_V1_SIZE = 4;

static uint8_t settingsCrc8(const uint8_t* p, uint8_t n) {
    uint8_t c = 0;
    while (n--) { c ^= *p++; for (uint8_t i = 0; i < 8; i++) c = (c & 0x80) ? (c << 1) ^ 0x07 : c << 1; }
    return c;
}

// Returns true if a valid block was read into s (else s is untouched).
static bool settingsLoad(KukuSettings& s) {
    uint16_t magic = EEPROM.read(EEPROM_SETTINGS_ADDR) | (EEPROM.read(EEPROM_SETTINGS_ADDR + 1) << 8);
    uint8_t ver = EEPROM.read(EEPROM_SETTINGS_ADDR + 2);
    if (magic != SETTINGS_MAGIC || (ver != 1 && ver != 2 && ver != SETTINGS_VERSION)) return false;
    KukuSettings t = s;                               // v1: IR fields keep caller defaults
    uint8_t n = (ver == 1) ? SETTINGS_V1_SIZE : sizeof(t);
    uint8_t* p = (uint8_t*)&t;
    for (uint8_t i = 0; i < n; i++) p[i] = EEPROM.read(EEPROM_SETTINGS_ADDR + 3 + i);
    if (settingsCrc8(p, n) != EEPROM.read(EEPROM_SETTINGS_ADDR + 3 + n)) return false;
    if (t.alertC < 0 || t.alertC > 100 || t.autoSleepPct < 1 || t.autoSleepPct > 90 || t.autoSleepOn > 1) return false;
    if (t.irOn > 1 || t.irSens < 1 || t.irSens > 6 || t.irReact > 1) { t.irOn = s.irOn; t.irSens = s.irSens; t.irReact = s.irReact; }
    // v3: D23 is under-chassis ground/cliff — never restore legacy proximity "laugh" react.
    if (ver < 3) t.irReact = 0;
    s = t;
    return true;
}

static uint16_t g_eepromWrites = 0;          // bytes physically written this boot

static void settingsSave(const KukuSettings& s) {
    const uint8_t* p = (const uint8_t*)&s;
    uint8_t blk[3 + sizeof(KukuSettings) + 1];
    blk[0] = SETTINGS_MAGIC & 0xFF; blk[1] = SETTINGS_MAGIC >> 8; blk[2] = SETTINGS_VERSION;
    memcpy(blk + 3, p, sizeof(s));
    blk[3 + sizeof(s)] = settingsCrc8(p, sizeof(s));
    for (uint8_t i = 0; i < sizeof(blk); i++) {
        if (EEPROM.read(EEPROM_SETTINGS_ADDR + i) != blk[i]) { EEPROM.write(EEPROM_SETTINGS_ADDR + i, blk[i]); g_eepromWrites++; }
    }
}
