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
#define SETTINGS_VERSION      4     // v4: adds EEPROM-persisted LM35 tempCalDeciC

#define EEPROM_WIFI_ADDR      0x40
#define WIFI_CREDS_MAGIC      0x5749      // "WI"
#define WIFI_CREDS_VERSION    1

struct KukuSettings {
    int8_t  alertC;          // temperature alert threshold, C (0..100)
    uint8_t autoSleepOn;     // 0/1
    uint8_t autoSleepPct;    // dark threshold %, 1..90
    uint8_t chimeOn;         // reserved (1)
    // v2
    uint8_t irOn;            // 0/1 proximity sensor enabled
    uint8_t irSens;          // 1..6 (lower = more sensitive)
    uint8_t irReact;         // 0/1 optional cliff-edge face (NOT floor laugh)
    // v4
    int16_t tempCalDeciC;    // LM35 calibration offset in 0.1 C (-250..+250)
};
static const uint8_t SETTINGS_V1_SIZE = 4;
static const uint8_t SETTINGS_V3_SIZE = 7;

struct KukuWifiCreds {
    char ssid[33];
    char pass[65];
};

static uint8_t settingsCrc8(const uint8_t* p, uint8_t n) {
    uint8_t c = 0;
    while (n--) { c ^= *p++; for (uint8_t i = 0; i < 8; i++) c = (c & 0x80) ? (c << 1) ^ 0x07 : c << 1; }
    return c;
}

static uint16_t g_eepromWrites = 0;          // bytes physically written this boot

static bool eepromReadBlock(uint16_t addr, uint16_t magic, uint8_t ver, uint8_t* out, uint8_t n) {
    uint16_t m = EEPROM.read(addr) | (EEPROM.read(addr + 1) << 8);
    if (m != magic || EEPROM.read(addr + 2) != ver) return false;
    for (uint8_t i = 0; i < n; i++) out[i] = EEPROM.read(addr + 3 + i);
    return settingsCrc8(out, n) == EEPROM.read(addr + 3 + n);
}

static void eepromWriteBlock(uint16_t addr, uint16_t magic, uint8_t ver, const uint8_t* p, uint8_t n) {
    uint8_t hdr[3] = { (uint8_t)(magic & 0xFF), (uint8_t)(magic >> 8), ver };
    for (uint8_t i = 0; i < 3; i++) {
        if (EEPROM.read(addr + i) != hdr[i]) { EEPROM.write(addr + i, hdr[i]); g_eepromWrites++; }
    }
    for (uint8_t i = 0; i < n; i++) {
        if (EEPROM.read(addr + 3 + i) != p[i]) { EEPROM.write(addr + 3 + i, p[i]); g_eepromWrites++; }
    }
    uint8_t crc = settingsCrc8(p, n);
    if (EEPROM.read(addr + 3 + n) != crc) { EEPROM.write(addr + 3 + n, crc); g_eepromWrites++; }
}

// Returns true if a valid block was read into s (else s is untouched).
static bool settingsLoad(KukuSettings& s) {
    uint16_t magic = EEPROM.read(EEPROM_SETTINGS_ADDR) | (EEPROM.read(EEPROM_SETTINGS_ADDR + 1) << 8);
    uint8_t ver = EEPROM.read(EEPROM_SETTINGS_ADDR + 2);
    if (magic != SETTINGS_MAGIC || (ver < 1 || ver > SETTINGS_VERSION)) return false;
    KukuSettings t = s;                               // v1/v3: newer fields keep caller defaults
    uint8_t n = (ver == 1) ? SETTINGS_V1_SIZE : ((ver <= 3) ? SETTINGS_V3_SIZE : (uint8_t)sizeof(t));
    uint8_t* p = (uint8_t*)&t;
    for (uint8_t i = 0; i < n; i++) p[i] = EEPROM.read(EEPROM_SETTINGS_ADDR + 3 + i);
    if (settingsCrc8(p, n) != EEPROM.read(EEPROM_SETTINGS_ADDR + 3 + n)) return false;
    if (t.alertC < 0 || t.alertC > 100 || t.autoSleepPct < 1 || t.autoSleepPct > 90 || t.autoSleepOn > 1) return false;
    if (t.irOn > 1 || t.irSens < 1 || t.irSens > 6 || t.irReact > 1) { t.irOn = s.irOn; t.irSens = s.irSens; t.irReact = s.irReact; }
    // v3: D23 is under-chassis ground/cliff — never restore legacy proximity "laugh" react.
    if (ver < 3) t.irReact = 0;
    if (ver < 4 || t.tempCalDeciC < -250 || t.tempCalDeciC > 250) t.tempCalDeciC = s.tempCalDeciC;
    s = t;
    return true;
}

static void settingsSave(const KukuSettings& s) {
    eepromWriteBlock(EEPROM_SETTINGS_ADDR, SETTINGS_MAGIC, SETTINGS_VERSION,
                     (const uint8_t*)&s, (uint8_t)sizeof(s));
}

static bool wifiCredsLoad(KukuWifiCreds& w) {
    KukuWifiCreds t;
    if (!eepromReadBlock(EEPROM_WIFI_ADDR, WIFI_CREDS_MAGIC, WIFI_CREDS_VERSION,
                         (uint8_t*)&t, (uint8_t)sizeof(t))) return false;
    t.ssid[sizeof(t.ssid) - 1] = '\0';
    t.pass[sizeof(t.pass) - 1] = '\0';
    if (t.ssid[0] == '\0') return false;
    w = t;
    return true;
}

static void wifiCredsSave(const char* ssid, const char* pass) {
    KukuWifiCreds w;
    memset(&w, 0, sizeof(w));
    strncpy(w.ssid, ssid ? ssid : "", sizeof(w.ssid) - 1);
    strncpy(w.pass, pass ? pass : "", sizeof(w.pass) - 1);
    eepromWriteBlock(EEPROM_WIFI_ADDR, WIFI_CREDS_MAGIC, WIFI_CREDS_VERSION,
                     (const uint8_t*)&w, (uint8_t)sizeof(w));
}

static void wifiCredsClear() {
    if (EEPROM.read(EEPROM_WIFI_ADDR) != 0xFF) { EEPROM.write(EEPROM_WIFI_ADDR, 0xFF); g_eepromWrites++; }
}
