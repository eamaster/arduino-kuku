// =====================================================================
// KukuMega.ino  --  Kuku Wi-Fi Emotion Display + Robot Chassis
// Board: Arduino Mega or Mega 2560, Processor: ATmega1280
//
// Required Libraries (install via Arduino Library Manager):
//   * Adafruit GFX Library                  (Adafruit)
//   * Adafruit PCD8544 Nokia 5110 LCD lib   (Adafruit)
//   * PubSubClient                          (knolleary)
//   * Adafruit Motor Shield library         (AFMotor v1 -- L293D M1/M2)
// Optional Libraries (only when enabled in config.h):
//   * RF24                                  (when SCANNER_ENABLED = 1)
//   * DFRobotDFPlayerMini                   (when VOICE_ENABLED   = 1)
// Note: NO WiFiEspAT and NO Servo.h needed -- ESP-01 uses zero-heap raw AT
//       in WiFiMqttManager.h, and shield SERV_2 (D9) uses ServoPulse.h bit-bang.
//
// WIRING SUMMARY
// ---------------------------------------------------------------------
// ESP-01 <--> Mega:
//   ESP VCC    <- MB102 3.3V
//   ESP GND    -> Common GND
//   ESP CH_PD  <- 3.3V via 10k
//   ESP RST    <- 3.3V via 10k
//   ESP GPIO0  <- 3.3V via 10k  (normal boot)
//   ESP GPIO2  <- 3.3V via 10k  (normal boot)
//   ESP TXD    -> Mega D17 (RX2) direct
//   ESP RXD    <- Mega D16 (TX2) via 1k/2.2k divider  (5V->3.3V)
//   220uF cap  across ESP 3.3V/GND (positive -> 3.3V)
//
// Nokia 5110 <--> Mega (each signal through independent 1k/2.2k divider):
//   LCD RST  <- D30   LCD CE  <- D31   LCD DC <- D32
//   LCD DIN  <- D33   LCD CLK <- D34
//   LCD VCC  <- MB102 3.3V    LCD GND -> Common GND
//   LCD BL   <- MB102 3.3V via 330 ohm (optional)
//
// Robot chassis (see config.h ROBOT_* / pin map):
//   L293D shield stacked; motors M1 (left, D11) / M2 (right, D3) @ ~1 kHz Fast PWM
//   US 180 deg pan servo on shield SERV_2 (Mega D9 / PH6 / OC2B); HY-SRF05 Trig D24 Echo D26
//   TCRT5000 cliff D28; HW-201 ground IR OUT D23; buzzer D22 tone()
//
// See config.h for pin #defines and timing constants.
// =====================================================================

#include <Arduino.h>
void kukuServoIdle();
#define SERVO_IDLE_HOOK() kukuServoIdle()
#include "config.h"
#include "Health.h"
#include "secrets.h"          // <-- copy secrets.example.h -> secrets.h and fill in

#include "ServoPulse.h"
#include "DisplayRenderer.h"
#include "CommandParser.h"
#include "StateManager.h"
#include "WiFiMqttManager.h"
#include "Sensors.h"
#include "Buzzer.h"
#include "Settings.h"
#if IR_ENABLED
#include "IR.h"
#endif
#if SCANNER_ENABLED
#include "Scanner.h"
#endif
#if VOICE_ENABLED
#include "Voice.h"
#endif
#if ROBOT_ENABLED
#include "RobotNav.h"
#endif
#include "BootSelfTest.h"

// -- Global objects ---------------------------------------------------
DisplayRenderer  display;
CommandParser    parser;
StateManager     state;
WiFiMqttManager  net;
TempSensor       temp;
Buzzer           buzzer;
#if IR_ENABLED
IrProx           ir;
static bool      irReact = IR_DEFAULT_REACT;
static uint32_t  lastIrEvtMs = 0, lastIrReactMs = 0;
static int8_t    irPendingEvt = -1;            // -1 none, 0 clear, 1 near
#endif
#if VOICE_ENABLED
VoicePlayer      voice;
#endif
#if ROBOT_ENABLED
RobotNav         nav;
#endif

static uint32_t lastTelemetryMs  = 0;
static bool     tempAlertActive  = false;
static float    alertThresholdC  = TEMP_ALERT_C;   // persisted in EEPROM (Settings.h)
static bool     settingsFromEeprom = false;

// Auto-sleep / dark-bright state (RAM only).
static bool     autoSleepOn      = AUTOSLEEP_DEFAULT_ON;
static uint8_t  autoSleepPct     = AUTOSLEEP_PCT;
static bool     isDark           = false;   // debounced dark state
static uint32_t darkSinceMs      = 0;       // 0 = not below threshold
static bool     autoSlept        = false;   // we put Kuku to sleep

#if SCANNER_ENABLED
BandScanner      scanner;
static uint32_t  lastScanLcdMs   = 0;
static uint16_t  scanSecs        = 0;
static uint8_t   scanFrameTick   = 0;
static uint32_t  scanStartMs     = 0;

// {"v":1,"id":"..","scan":"report","secs":S,"sweeps":N,"top":[[ch,pct],..],
//  "wifiBusiest":n,"wifiHome":n}   (< 200 bytes; MQTT_PACKET_SIZE 256)
static void publishScanReport(const char* reqId) {
    uint8_t ch[5], pct[5];
    uint8_t n = scanner.top(ch, pct, 5);
    char buf[232];
    int len = snprintf_P(buf, sizeof(buf),
        PSTR("{\"v\":1,\"id\":\"%s\",\"scan\":\"report\",\"secs\":%u,\"sweeps\":%u,\"top\":["),
        reqId, scanSecs, scanner.sweeps());
    for (uint8_t i = 0; i < n && len < (int)sizeof(buf) - 16; i++)
        len += snprintf_P(buf + len, sizeof(buf) - len, PSTR("%s[%u,%u]"),
                          i ? "," : "", ch[i], pct[i]);
    if (len < (int)sizeof(buf) - 40)
        snprintf_P(buf + len, sizeof(buf) - len, PSTR("],\"wifiBusiest\":%u,\"wifiHome\":%u}"),
                   scanner.busiestWifi(), net.wifiChannel());
#if DEBUG_ENABLED
    Serial.print(F("[SCAN] report: ")); Serial.println(buf);
#endif
    net.publishEvent(buf);
    // Full per-channel hit % (avg over scan) in 3 parts of 42 channels.
    for (uint8_t part = 0; part < 3; part++) {
        int l = snprintf_P(buf, sizeof(buf), PSTR("{\"v\":1,\"scan\":\"spec\",\"from\":%u,\"sw\":%u,\"p\":["),
                           part * 42, scanner.sweeps());
        for (uint8_t k = part * 42; k < part * 42 + 42 && l < (int)sizeof(buf) - 6; k++)
            l += snprintf_P(buf + l, sizeof(buf) - l, PSTR("%s%u"), k % 42 ? "," : "", scanner.pctOf(k));
        snprintf_P(buf + l, sizeof(buf) - l, PSTR("]}"));
        net.publishEvent(buf);
    }
}

static void endScan(const char* reqId) {
    scanner.stop();
    scanSecs = scanner.elapsedS();
    display.exitScan();
    display.setConnectedDot(net.isMqttConnected());
    publishScanReport(reqId);
}
#endif

#if IR_ENABLED
#define IR_ON_V    (ir.enabled() ? 1 : 0)
#define IR_SENS_V  ir.sens()
#define IR_REACT_V (irReact ? 1 : 0)
#else
#define IR_ON_V 0
#define IR_SENS_V 0
#define IR_REACT_V 0
#endif
// -- Health monitoring ------------------------------------------------
// Module states: 1 = up, 0 = down. Debounced; events only on change.
enum : uint8_t { M_NRF = 0, M_LM35, M_LDR, M_ESP, M_IR, M_COUNT };
static const char MN_NRF[] PROGMEM = "nrf";
static const char MN_LM35[] PROGMEM = "lm35";
static const char MN_LDR[] PROGMEM = "ldr";
static const char MN_ESP[] PROGMEM = "esp";
static const char MN_IR[] PROGMEM = "ir";
static const char* const MOD_NAMES[M_COUNT] = { MN_NRF, MN_LM35, MN_LDR, MN_ESP, MN_IR };

struct ModState { uint8_t up; uint8_t bad; uint8_t good; bool pending; };
static ModState mods[M_COUNT];
static uint32_t simUntilMs[3] = {0, 0, 0};     // test: forced fault nrf/lm35/ldr
static bool     readySent = false, pendingReady = false, pendingHb = false, bootRobotEvtSent = false;
static char     pendingHealthId[32];
static bool     pendingHealth = false;
static uint32_t lastHbMs = 0, lastNrfProbeMs = 0, lastEspResetMs = 0, ldrStuckSinceMs = 0;
static char     hbuf[352];                      // shared health JSON buffer

static bool simActive(uint8_t m) {
    return m < 3 && simUntilMs[m] && (int32_t)(millis() - simUntilMs[m]) < 0;
}

// Feed one sample; state flips after `need` consecutive opposite samples.
static void modSample(uint8_t m, bool ok, uint8_t need) {
    if (simActive(m)) ok = false;
    ModState& s = mods[m];
    if (ok) { s.bad = 0; if (s.good < 255) s.good++; } else { s.good = 0; if (s.bad < 255) s.bad++; }
    if (s.up && s.bad >= need)       { s.up = 0; s.pending = true; }
    else if (!s.up && s.good >= need) { s.up = 1; s.pending = true; }
}

static bool anyModuleDown() {
    for (uint8_t i = 0; i < M_COUNT; i++) {
#if !SCANNER_ENABLED
        if (i == M_NRF) continue;
#endif
        if (!mods[i].up) return true;
    }
    return false;
}

// "mod":{"nrf":1,"lm35":1,"ldr":1,"esp":1,"lcd":"assumed"}
static int appendMods(char* b, int len, int cap) {
    len += snprintf_P(b + len, cap - len, PSTR("\"mod\":{"));
    for (uint8_t i = 0; i < M_COUNT && len < cap; i++) {
#if !SCANNER_ENABLED
        if (i == M_NRF) continue;   // NRF removed: omit from health
#endif
        len += snprintf_P(b + len, cap - len, PSTR("\"%S\":%u,"), MOD_NAMES[i], mods[i].up);
    }
    if (len < cap) len += snprintf_P(b + len, cap - len, PSTR("\"lcd\":\"assumed\"}"));
    return len;
}

static bool healthBusy() {
#if SCANNER_ENABLED
    if (scanner.isActive()) return true;           // defer: keep the ESP link free
#endif
    return !net.isMqttConnected();
}

// type: ready | reconnected (retained), hb (heartbeat), health (cmd reply).
static bool publishHealthReport(const __FlashStringHelper* type, const char* reqId, bool retained, bool full) {
    const int cap = sizeof(hbuf);
    char t[10]; temp.format(t, sizeof(t));
    int len = snprintf_P(hbuf, cap, PSTR("{\"v\":1,\"type\":\"%S\","), (PGM_P)type);
    if (reqId) len += snprintf_P(hbuf + len, cap - len, PSTR("\"id\":\"%s\","), reqId);
    if (full)
        len += snprintf_P(hbuf + len, cap - len, PSTR("\"fw\":\"%S\",\"rst\":\"%S\",\"joinMs\":%lu,"),
                          PSTR(KUKU_FW_VERSION), resetCauseP(), (unsigned long)net.wifiUpMs());
    len += snprintf_P(hbuf + len, cap - len, PSTR("\"up\":%lu,\"ram\":%d,\"rssi\":%d,\"rc\":%u,\"espRst\":%u,"),
                      (unsigned long)(millis() / 1000UL), freeRam(), net.rssi(),
                      net.connectCount() ? net.connectCount() - 1 : 0, net.espResetCount());
    if (full)
        len += snprintf_P(hbuf + len, cap - len, PSTR("\"cfg\":[%d,%u,%u,%u,%u,%u,%u],\"lcdUs\":[%lu,%lu],\"blk\":[%u,%u],"),
                          (int)alertThresholdC, autoSleepOn ? 1 : 0, autoSleepPct, settingsFromEeprom ? 1 : 0,
                          IR_ON_V, IR_SENS_V, IR_REACT_V,
                          (unsigned long)display.lastDrawUs(), (unsigned long)display.lastPushUs(), display.blinks(), display.dbgEmotion());
    len = appendMods(hbuf, len, cap);
    if (len < cap) len += snprintf_P(hbuf + len, cap - len, PSTR(",\"tempC\":%s,\"lightPct\":%u}"), t, temp.lightPct());
    if (len >= cap - 1 || len > (int)(MQTT_PACKET_SIZE - 40)) {   // never truncate silently
        len = snprintf_P(hbuf, cap, PSTR("{\"v\":1,\"type\":\"%S\",\"err\":\"too_long\"}"), (PGM_P)type);
    }
#if DEBUG_ENABLED
    Serial.print(F("[HEALTH] ")); Serial.print(len); Serial.print(F("B ")); Serial.println(hbuf);
#endif
    return net.publishHealth(hbuf, retained);
}

static void publishModuleEvent(uint8_t m) {
    char b[96];
    snprintf_P(b, sizeof(b), PSTR("{\"v\":1,\"type\":\"module\",\"module\":\"%S\",\"state\":\"%S\"}"),
               MOD_NAMES[m], mods[m].up ? PSTR("up") : PSTR("down"));
    if (net.publishHealth(b, false)) mods[m].pending = false;
}

static void healthInitModules() {
    for (uint8_t i = 0; i < M_COUNT; i++) { mods[i].up = 1; mods[i].bad = mods[i].good = 0; mods[i].pending = false; }
#if SCANNER_ENABLED
    mods[M_NRF].up = scanner.isOk() ? 1 : 0;
#else
    mods[M_NRF].up = 1;   // NRF removed: never report unhealthy
#endif
    float c = temp.tempC();
    mods[M_LM35].up = (temp.isValid() && c > 0.05f && c <= LM35_MAX_C) ? 1 : 0;
    uint16_t r = temp.lightRaw();
    mods[M_LDR].up = 1;                          // needs LDR_STUCK_MS to call it stuck
    if (r == 0 || r >= 1023) ldrStuckSinceMs = millis() ? millis() : 1;
}

static void healthLoop(uint8_t sensorFlags) {
    kukuFeed();
    uint32_t now = millis();      // fresh: net.loop() may have advanced time / g_espLastRxMs
    if (sensorFlags & 1) {                                     // LM35: 3 samples = 15 s
        float c = temp.tempC();
        modSample(M_LM35, temp.isValid() && c > 0.05f && c <= LM35_MAX_C, 3);
    }
    if (sensorFlags & 2) {                                     // LDR stuck rail > 30 s
        uint16_t r = temp.lightRaw();
        bool rail = (r == 0 || r >= 1023);
        if (!rail) ldrStuckSinceMs = 0;
        else if (!ldrStuckSinceMs) ldrStuckSinceMs = now ? now : 1;
        bool stuck = rail && (now - ldrStuckSinceMs >= LDR_STUCK_MS);
        modSample(M_LDR, !stuck, stuck ? 1 : 3);
    }
#if SCANNER_ENABLED
    if (now - lastNrfProbeMs >= NRF_PROBE_MS && !scanner.isActive()) {
        lastNrfProbeMs = now;
        modSample(M_NRF, scanner.probe(), 2);
    }
#endif
    {                                                          // ESP liveness
        bool silent = (int32_t)(now - g_espLastRxMs) > (int32_t)ESP_SILENT_MS;
        modSample(M_ESP, !silent, 1);
        if (silent && now - lastEspResetMs > ESP_SILENT_MS) {
            lastEspResetMs = now;
            net.resetEsp();
        }
    }
#if IR_ENABLED
    if (ir.enabled()) modSample(M_IR, !ir.stuck(), 1);
#else
    mods[M_IR].up = 0;
#endif
    display.setHealthFlag(anyModuleDown());

    if (net.isMqttConnected() && now - lastHbMs >= HEARTBEAT_MS) { lastHbMs = now; pendingHb = true; }

    if (healthBusy()) return;                                  // deferred while scanning / offline
    if (pendingReady) {
        if (publishHealthReport(readySent ? F("reconnected") : F("ready"), nullptr, true, true)) {
            readySent = true; pendingReady = false;
#if ROBOT_ENABLED
            if (!bootRobotEvtSent) {
                char bevt[160];
                if (formatBootRobotEvt(bevt, sizeof(bevt))) {
                    if (net.publishEvent(bevt)) {
                        bootRobotEvtSent = true;
                        Serial.println(F("[BOOT] MQTT robot evt=boot published once"));
                    }
                }
            }
#endif
        }
        return;                                                // one publish per loop
    }
    if (pendingHealth) {
        net.queryLinkLive();
        publishHealthReport(F("health"), pendingHealthId, false, true);
        pendingHealth = false;
        return;
    }
    for (uint8_t i = 0; i < M_COUNT; i++)
        if (mods[i].pending) { publishModuleEvent(i); return; }
    if (pendingHb) {
        net.queryLinkLive();                                   // live RSSI + ESP liveness
        publishHealthReport(F("hb"), nullptr, false, false);
        pendingHb = false;
    }
}

// -- Wi-Fi AP list (AT+CWLAP) -----------------------------------------
// Stored compactly, then published as event chunks (< 280 B each):
// {"v":1,"id":..,"wifiscan":"aps","part":i,"of":n,"aps":[["ssid",ch,rssi,ecn],..]}
// last part adds "home":["<WIFI_SSID>",ch,rssi] (from AT+CWJAP?).
struct ApEntry { char ssid[25]; uint8_t ch; int8_t rssi; uint8_t ecn; };
static const uint8_t MAX_APS = 16;
static ApEntry  apList[MAX_APS];
static uint8_t  apCount = 0, apSeen = 0;
static void onAp(const char* ssid, uint8_t ch, int8_t rssi, uint8_t ecn) {
    apSeen++;
    uint8_t slot = apCount;
    if (apCount >= MAX_APS) {                       // keep the strongest
        slot = 0;
        for (uint8_t i = 1; i < MAX_APS; i++) if (apList[i].rssi < apList[slot].rssi) slot = i;
        if (rssi <= apList[slot].rssi) return;
    } else apCount++;
    strncpy(apList[slot].ssid, ssid, sizeof(apList[slot].ssid) - 1);
    apList[slot].ssid[sizeof(apList[slot].ssid) - 1] = '\0';
    apList[slot].ch = ch; apList[slot].rssi = rssi; apList[slot].ecn = ecn;
}
static void doWifiScan(const char* reqId) {
    apCount = apSeen = 0;
    uint32_t t0 = millis();
    int r = net.listAps(onAp);
    uint16_t ms = (uint16_t)min(65535UL, millis() - t0);
    net.queryLinkLive();                            // home AP channel + RSSI
    const uint8_t PER = 3;
    uint8_t parts = apCount ? (apCount + PER - 1) / PER : 1;
    const int cap = sizeof(hbuf);
    for (uint8_t part = 0; part < parts; part++) {
        int len = snprintf_P(hbuf, cap, PSTR("{\"v\":1,\"id\":\"%s\",\"wifiscan\":\"aps\",\"ok\":%S,\"part\":%u,\"of\":%u,\"aps\":["),
                             reqId, r >= 0 ? PSTR("true") : PSTR("false"), part + 1, parts);
        for (uint8_t i = part * PER; i < apCount && i < (part + 1) * PER && len < cap - 48; i++)
            len += snprintf_P(hbuf + len, cap - len, PSTR("%s[\"%s\",%u,%d,%u]"),
                              i % PER ? "," : "", apList[i].ssid, apList[i].ch, apList[i].rssi, apList[i].ecn);
        len += snprintf_P(hbuf + len, cap - len, PSTR("]"));
        if (part == parts - 1)
            len += snprintf_P(hbuf + len, cap - len, PSTR(",\"seen\":%u,\"ms\":%u,\"home\":[\"%s\",%u,%d]"),
                              apSeen, ms, net.currentSsid(), net.wifiChannel(), net.rssi());
        snprintf_P(hbuf + len, cap - len, PSTR("}"));
        net.publishEvent(hbuf);
        net.loop();                                 // keep MQTT serviced between chunks
    }
}

// Drop the bridge's duplicate deliveries: same payload within 500 ms window.
// Manual movement, drive actions, mode switches and robot queries are NEVER dropped so response is instantaneous!
static bool isDuplicateCmd(const uint8_t* p, unsigned int n) {
    if (!p || n == 0 || n > 256) return false;
    char safeBuf[128];
    uint8_t copyLen = (n < sizeof(safeBuf) - 1) ? (uint8_t)n : (uint8_t)(sizeof(safeBuf) - 1);
    memcpy(safeBuf, p, copyLen);
    safeBuf[copyLen] = '\0';
    if (strstr(safeBuf, "\"action\"") || strstr(safeBuf, "\"mode\"") || strstr(safeBuf, "\"robot\"")) {
        return false;
    }
    static uint16_t lastCrc = 0; static uint16_t lastLen = 0; static uint32_t lastMs = 0;
    uint16_t crc = 0xFFFF;
    for (unsigned int i = 0; i < n; i++) {
        crc ^= p[i];
        for (uint8_t b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
    }
    uint32_t now = millis();
    bool dup = lastMs && crc == lastCrc && n == lastLen && now - lastMs < 500UL;
    lastCrc = crc; lastLen = n; lastMs = now;
    return dup;
}

static void loadSettings() {
    KukuSettings s;
    s.irOn = IR_DEFAULT_ON; s.irSens = IR_DEFAULT_SENS; s.irReact = IR_DEFAULT_REACT;
    s.tempCalDeciC = TEMP_CAL_DECI_DEFAULT;
    if (settingsLoad(s)) {
        alertThresholdC = s.alertC; autoSleepOn = s.autoSleepOn; autoSleepPct = s.autoSleepPct;
        settingsFromEeprom = true;
    }
    temp.setCalDeciC(s.tempCalDeciC);
#if IR_ENABLED
    ir.setEnabled(s.irOn); ir.setSens(s.irSens); irReact = s.irReact;
#endif
}
static void saveSettings() {          // byte-compare writes: no-op if unchanged
    KukuSettings s;
    s.alertC = (int8_t)alertThresholdC; s.autoSleepOn = autoSleepOn ? 1 : 0;
    s.autoSleepPct = autoSleepPct; s.chimeOn = 1;
    s.irOn = IR_ON_V; s.irSens = IR_ENABLED ? IR_SENS_V : IR_DEFAULT_SENS; s.irReact = IR_REACT_V;
    s.tempCalDeciC = temp.calDeciC();
    settingsSave(s);
}

    // Publish {"v":1,"id":"<DEVICE_ID>","tempC":24.3,"tempCalC":-4.9,...} (retained)
    // Reuses static hbuf[352] to keep ATmega1280 peak stack usage small.
    static uint16_t sampleId = 0;
    static uint32_t sampledAt = 0;
    static void publishTelemetry() {
        if (++sampleId == 0) ++sampleId;
        sampledAt = millis();
        char t[10], tc[10];
        temp.format(t, sizeof(t));
        temp.formatCal(tc, sizeof(tc));
        int n = snprintf_P(hbuf, sizeof(hbuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"tempC\":%s,\"tempCalC\":%s,\"lightPct\":%u,\"light\":%u,\"lightRaw\":%u,\"ssid\":\"%s\",\"rssi\":%d"),
                   DEVICE_ID, t, tc, temp.lightPct(), temp.lightPct(), temp.lightRaw(), net.currentSsid(), (int)net.rssi());
#if ROBOT_ENABLED
        if (n < 0 || (size_t)n >= sizeof(hbuf)) return;
        n += snprintf_P(hbuf + n, sizeof(hbuf) - n,
                   PSTR(",\"cm\":%u,\"dist\":%u,\"l\":%u,\"c\":%u,\"r\":%u,\"mode\":\"%s\",\"st\":\"%c\",\"ir\":%u,\"cliff\":%u,\"hole\":%u,\"pwm\":%u"),
                   (unsigned)nav.distCm(), (unsigned)nav.distCm(),
                   (unsigned)nav.leftCm(), (unsigned)nav.centerCm(), (unsigned)nav.rightCm(),
                   nav.modeStr(), nav.stateChar(),
                   nav.isHoleOrSpaceAtBottom() ? 1 : 0,
                   nav.tcrtRawCliff() ? 1 : 0,
                   nav.isHoleOrSpaceAtBottom() ? 1 : 0,
                   (unsigned)nav.motors().speed());
#endif
        if (n < 0 || (size_t)n >= sizeof(hbuf)) return;
        int tail = snprintf_P(hbuf + n, sizeof(hbuf) - n, PSTR(",\"sample\":%u,\"emotion\":\"%S\"}"),
                              sampleId, emotionToStringP(state.displayEmotion()));
        if (tail < 0 || (size_t)tail >= sizeof(hbuf) - n) return;
        net.publishTelemetry(hbuf);
        lastTelemetryMs = millis();
    }

// One-shot high-temperature alert with hysteresis.
static void checkTempAlert() {
    if (!temp.isValid()) return;
    float c = temp.tempC();
    if (!tempAlertActive && c >= alertThresholdC) {
        tempAlertActive = true;
        char t[10];
        temp.format(t, sizeof(t));
        char buf[96];
        snprintf_P(buf, sizeof(buf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"alert\":\"temp_high\",\"tempC\":%s}"),
                   DEVICE_ID, t);
        net.publishEvent(buf);
    } else if (tempAlertActive && c < (alertThresholdC - TEMP_ALERT_HYST_C)) {
        tempAlertActive = false;
    }
}

// Dark/bright detection (debounced), events, and auto-sleep face.
static void publishLightEvent(bool dark) {
    char buf[96];
    snprintf_P(buf, sizeof(buf),
               PSTR("{\"v\":1,\"id\":\"%s\",\"light\":\"%S\",\"lightPct\":%u}"),
               DEVICE_ID, dark ? PSTR("dark") : PSTR("bright"), temp.lightPct());
    net.publishEvent(buf);
}

static void checkLight(uint32_t now) {
    uint8_t p = temp.lightPct();
    if (!isDark) {
        if (p < autoSleepPct) {
            if (darkSinceMs == 0) darkSinceMs = now ? now : 1;
            if (now - darkSinceMs >= AUTOSLEEP_DELAY_MS) {
                isDark = true;
                publishLightEvent(true);
                // Only sleep from a plain neutral face (never override a
                // commanded emotion that still has a TTL running).
                if (autoSleepOn && state.getCurrentEmotion() == Emotion::NEUTRAL &&
                    !state.hasActiveTtl()) {
                    state.applyEmotion(Emotion::SLEEPING, 0);
                    autoSlept = true;
                    display.drawEmotion(state.displayEmotion());
                    display.setConnectedDot(net.isMqttConnected());
                }
            }
        } else {
            darkSinceMs = 0;
        }
    } else if (p >= autoSleepPct + AUTOSLEEP_HYST) {
        isDark = false;
        darkSinceMs = 0;
        publishLightEvent(false);
        if (autoSlept && state.getCurrentEmotion() == Emotion::SLEEPING) {
            state.applyEmotion(Emotion::NEUTRAL, 0);
            display.drawEmotion(state.displayEmotion());
            display.setConnectedDot(net.isMqttConnected());
        }
        autoSlept = false;
    }
}

// -- Timing -----------------------------------------------------------
static uint32_t lastConnDotUpdate = 0;
static bool     lastConnDotState  = false;

// -- MQTT message callback (called by PubSubClient from net.loop()) ---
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

    if (isDuplicateCmd(payload, length)) {
#if DEBUG_ENABLED
        Serial.println(F("[MSG] Duplicate dropped"));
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

    // Non-emotion commands: temperature query / calibration / buzzer beep.
    if (cmd.type == CmdType::TEMP) {
        if (cmd.tempReset) {
            temp.setCalDeciC(0);
            temp.sample(true);
            saveSettings();
        } else if (cmd.tempHasActual) {
            temp.calibrateToActualDeciC(cmd.tempValDeci);
            saveSettings();
        } else if (cmd.tempHasOffset) {
            temp.setCalDeciC(cmd.tempValDeci);
            temp.sample(true);
            saveSettings();
        } else {
            temp.sample();
        }
        display.setTemp(temp.tempC());
        char t[10], tr[10], tc[10];
        temp.format(t, sizeof(t));
        temp.formatRaw(tr, sizeof(tr));
        temp.formatCal(tc, sizeof(tc));
        char ackBuf[160];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":true,\"cmd\":\"temp\",\"tempC\":%s,\"rawTempC\":%s,\"tempCalC\":%s,\"lightPct\":%u}"),
                   cmd.id, t, tr, tc, temp.lightPct());
        net.publishEvent(ackBuf);
        // Defer retained telemetry publish by ~180 ms so ESP-01 runs one AT+CIPSEND per tick.
        lastTelemetryMs = millis() - (TELEMETRY_INTERVAL_MS - 180UL);
        return;
    }
    if (cmd.type == CmdType::SAY) {
        bool ok = true;
#if SCANNER_ENABLED
        if (scanner.isActive()) ok = false;          // LCD shows the bar graph
#endif
        if (ok) display.say(cmd.text, cmd.secs);
        char b[96];
        snprintf_P(b, sizeof(b), PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":%S,\"cmd\":\"say\",\"secs\":%u}"),
                   cmd.id, ok ? PSTR("true") : PSTR("false"), cmd.secs);
        net.publishEvent(b);
        return;
    }
    if (cmd.type == CmdType::WIFISCAN) {
#if SCANNER_ENABLED
        if (scanner.isActive()) {                   // NRF scan owns the loop; refuse
            char b[80];
            snprintf_P(b, sizeof(b), PSTR("{\"v\":1,\"id\":\"%s\",\"wifiscan\":\"aps\",\"ok\":false,\"err\":\"busy\"}"), cmd.id);
            net.publishEvent(b);
            return;
        }
#endif
        doWifiScan(cmd.id);
        return;
    }
    if (cmd.type == CmdType::WIFI) {
#if SCANNER_ENABLED
        if (scanner.isActive()) {
            char b[96];
            snprintf_P(b, sizeof(b), PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":false,\"cmd\":\"wifi\",\"err\":\"busy\"}"), cmd.id);
            net.publishEvent(b);
            return;
        }
#endif
        const char* nextSsid = cmd.wifiReset ? WIFI_SSID : cmd.wifiSsid;
        const char* nextPass = cmd.wifiReset ? WIFI_PASSWORD : cmd.wifiPass;
        if (cmd.wifiReset) wifiCredsClear();
        char b[128];
        snprintf_P(b, sizeof(b),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":true,\"cmd\":\"wifi\",\"evt\":\"switching\",\"ssid\":\"%s\",\"reset\":%S}"),
                   cmd.id, nextSsid, cmd.wifiReset ? PSTR("true") : PSTR("false"));
        net.publishEvent(b);
        net.loop();
        delay(80);
        char msgBuf[48];
        snprintf_P(msgBuf, sizeof(msgBuf), PSTR("WIFI SWITCH|%s"), nextSsid);
        display.say(msgBuf, 6);
        net.switchWifi(nextSsid, nextPass, !cmd.wifiReset);
        return;
    }
    if (cmd.type == CmdType::HEALTH) {
        // Optional tests: hang (soft watchdog), nrf|lm35|ldr (simulated fault
        // for 60 s), espreset (forced ESP reset + reconnect).
        if (strcmp_P(cmd.test, PSTR("hang")) == 0) {
            net.publishEvent("{\"v\":1,\"test\":\"hang\"}");
            for (;;) {}                                  // soft watchdog must restart us
        }
        if (strcmp_P(cmd.test, PSTR("espreset")) == 0) { lastEspResetMs = millis(); net.resetEsp(); return; }
        if (strcmp_P(cmd.test, PSTR("nrf")) == 0)  { simUntilMs[M_NRF]  = millis() + 60000UL; lastNrfProbeMs = 0; }
        if (strcmp_P(cmd.test, PSTR("lm35")) == 0) simUntilMs[M_LM35] = millis() + 60000UL;
        if (strcmp_P(cmd.test, PSTR("ldr")) == 0)  simUntilMs[M_LDR]  = millis() + 60000UL;
        strncpy(pendingHealthId, cmd.id, sizeof(pendingHealthId) - 1);
        pendingHealthId[sizeof(pendingHealthId) - 1] = '\0';
        pendingHealth = true;                            // sent from loop (deferred during scan)
        return;
    }
    if (cmd.type == CmdType::LIGHT) {
        temp.sampleLight();
        display.setLight(temp.lightPct());
        char ackBuf[112];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":true,\"cmd\":\"light\",\"lightPct\":%u,\"lightRaw\":%u}"),
                   cmd.id, temp.lightPct(), temp.lightRaw());
        net.publishEvent(ackBuf);
        return;
    }
    if (cmd.type == CmdType::AUTOSLEEP) {
        autoSleepOn = cmd.on;
        if (cmd.pct > 0) autoSleepPct = (uint8_t)cmd.pct;
        darkSinceMs = 0;
        if (!autoSleepOn && autoSlept && state.getCurrentEmotion() == Emotion::SLEEPING) {
            state.applyEmotion(Emotion::NEUTRAL, 0);       // wake up now
            display.drawEmotion(state.displayEmotion());
            display.setConnectedDot(true);
        }
        if (!autoSleepOn) autoSlept = false;
        saveSettings();
        char ackBuf[112];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":true,\"cmd\":\"autosleep\",\"on\":%S,\"pct\":%u}"),
                   cmd.id, autoSleepOn ? PSTR("true") : PSTR("false"), autoSleepPct);
        net.publishEvent(ackBuf);
        return;
    }
#if ROBOT_ENABLED
    if (cmd.type == CmdType::ROBOT) {
        const bool isStatusAction = (!strcmp(cmd.robotAction, "status"));
        const bool isStatusQuery =
            (cmd.robotMode < 0 && cmd.robotOn < 0 && (!cmd.robotAction[0] || isStatusAction));
        // mode takes precedence; on true/false maps to auto/off for compat
        bool modeChanged = false;
        if (cmd.robotMode >= 0) {
            if (cmd.robotMode == 0) nav.setMode(RobotMode::OFF);
            else if (cmd.robotMode == 1) nav.setMode(RobotMode::AUTO);
            else nav.setMode(RobotMode::MANUAL);
            modeChanged = true;
        } else if (cmd.robotOn >= 0) {
            nav.setEnabled(cmd.robotOn == 1);
            modeChanged = true;
        }
        if (cmd.robotSpeed >= 0) nav.setSpeed((uint8_t)cmd.robotSpeed);
        if (isStatusQuery || isStatusAction) {
            nav.idlePing();
            // Sample LM35 BEFORE sampleLight() so DEFAULT 5V AREF switch cannot disturb LM35!
            temp.sample();
#if LIGHT_ENABLED
            temp.sampleLight();
#endif
            display.setTemp(temp.tempC());
            display.setLight(temp.lightPct());
        }
        bool actOk = true;
        if (cmd.robotAction[0] && !isStatusAction) {
            actOk = nav.manualAction(cmd.robotAction,
                             cmd.robotSpeed >= 0 ? (uint8_t)cmd.robotSpeed : 0,
                             cmd.robotMs);
        }
        // Single MQTT ACK carries complete state (+ scan distances when scan/span ran).
        // Suppress redundant queued mode/manual/scan event so AT+CIPSEND runs only once!
        nav.clearPendingEvt();
        const bool hasScan = (!strcmp(cmd.robotAction, "scan") || !strcmp(cmd.robotAction, "span"));
        char ackBuf[220];
        if (hasScan) {
            snprintf_P(ackBuf, sizeof(ackBuf),
                       PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":%S,\"cmd\":\"robot\",\"evt\":\"scan\",\"on\":%S,\"mode\":\"%s\",\"st\":\"%c\",\"cm\":%u,\"l\":%u,\"c\":%u,\"r\":%u,\"action\":\"%s\"}"),
                       cmd.id, actOk ? PSTR("true") : PSTR("false"),
                       nav.enabled() ? PSTR("true") : PSTR("false"),
                       nav.modeStr(), nav.stateChar(), (unsigned)nav.distCm(),
                       (unsigned)nav.leftCm(), (unsigned)nav.centerCm(), (unsigned)nav.rightCm(),
                       cmd.robotAction);
        } else {
            snprintf_P(ackBuf, sizeof(ackBuf),
                       PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":%S,\"cmd\":\"robot\",\"on\":%S,\"mode\":\"%s\",\"st\":\"%c\",\"cm\":%u,\"l\":%u,\"c\":%u,\"r\":%u,\"spd\":%u%S,\"action\":\"%s\"}"),
                       cmd.id, actOk ? PSTR("true") : PSTR("false"),
                       nav.enabled() ? PSTR("true") : PSTR("false"),
                       nav.modeStr(), nav.stateChar(), (unsigned)nav.distCm(),
                       (unsigned)nav.leftCm(), (unsigned)nav.centerCm(), (unsigned)nav.rightCm(),
                       (unsigned)nav.motors().speed(),
                       (isStatusQuery || isStatusAction) ? PSTR(",\"status\":true") : PSTR(""),
                       cmd.robotAction[0] ? cmd.robotAction : "");
        }
        net.publishEvent(ackBuf);
        if (hasScan) {
            lastTelemetryMs = millis();
        } else if (modeChanged || isStatusQuery || isStatusAction) {
            lastTelemetryMs = millis() - (TELEMETRY_INTERVAL_MS - 150UL);
        }
#if DEBUG_ENABLED
        Serial.print(F("[ROBOT] mode=")); Serial.print(nav.modeStr());
        Serial.print(F(" en=")); Serial.println(nav.enabled() ? F("1") : F("0"));
#endif
        return;
    }
#else
    if (cmd.type == CmdType::ROBOT) {
        char ackBuf[96];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":false,\"cmd\":\"robot\",\"err\":\"disabled\"}"),
                   cmd.id);
        net.publishEvent(ackBuf);
        return;
    }
#endif
#if IR_ENABLED
    if (cmd.type == CmdType::IR) {
        if (cmd.irOn >= 0) { ir.setEnabled(cmd.irOn); if (!cmd.irOn) { display.setProx(false); mods[M_IR].up = 1; } }
        if (cmd.irSens > 0) ir.setSens(cmd.irSens);
        if (cmd.irReact >= 0) irReact = cmd.irReact;
        if (!strcmp_P(cmd.test, PSTR("carrier"))) ir.startTest(1, cmd.secs);
        else if (!strcmp_P(cmd.test, PSTR("led"))) ir.startTest(2, cmd.secs);
        else if (!strcmp_P(cmd.test, PSTR("stop"))) ir.stopTest();
        if (cmd.irOn >= 0 || cmd.irSens > 0 || cmd.irReact >= 0) saveSettings();
        char b[260];
        snprintf_P(b, sizeof(b), PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":true,\"cmd\":\"ir\",\"on\":%u,\"sens\":%u,\"react\":%u,\"near\":%u,\"str\":%u,\"base\":%u,\"sat\":%u,\"amb\":%u,\"ambPct\":%u,\"bits\":%u,\"idleLow\":%u,\"test\":%u,\"secs\":%u,\"cnt\":%u}"),
                   cmd.id, IR_ON_V, ir.sens(), irReact ? 1 : 0, ir.near() ? 1 : 0, ir.strength(), ir.baseline(),
                   ir.saturated() ? 1 : 0, ir.ambientSweeps(), ir.ambientPct(), ir.rawBits(), ir.rxIdleLow() ? 1 : 0,
                   ir.testing(), ir.testing() ? cmd.secs : 0, ir.nearCount());
        net.publishEvent(b);
        return;
    }
#else
    if (cmd.type == CmdType::IR) {
        char ackBuf[96];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":false,\"cmd\":\"ir\",\"err\":\"disabled\"}"),
                   cmd.id);
        net.publishEvent(ackBuf);
        return;
    }
#endif
    if (cmd.type == CmdType::ALERT) {
        alertThresholdC = cmd.alertC;
        saveSettings();
        tempAlertActive = false;            // re-arm with the new threshold
        char ackBuf[96];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":true,\"cmd\":\"alert\",\"alertC\":%d}"),
                   cmd.id, cmd.alertC);
        net.publishEvent(ackBuf);
        checkTempAlert();
        return;
    }
    if (cmd.type == CmdType::BUZZ) {
        buzzer.beep(cmd.freq, cmd.ms);
        char ackBuf[96];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":true,\"cmd\":\"buzz\",\"freq\":%u,\"ms\":%u}"),
                   cmd.id, cmd.freq, cmd.ms);
        net.publishEvent(ackBuf);
        return;
    }

#if SCANNER_ENABLED
    if (cmd.type == CmdType::SCAN) {
        bool ok = true;
        if (cmd.on) {
            ok = scanner.start(cmd.secs);
            if (ok) { scanSecs = cmd.secs; display.enterScan(); lastScanLcdMs = 0; scanFrameTick = 0; scanStartMs = millis(); }
        }
        char ackBuf[112];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":%S,\"cmd\":\"scan\",\"on\":%S,\"secs\":%u}"),
                   cmd.id, ok ? PSTR("true") : PSTR("false"),
                   cmd.on ? PSTR("true") : PSTR("false"), cmd.secs);
        net.publishEvent(ackBuf);
        if (!cmd.on && scanner.isActive()) endScan(DEVICE_ID);
        return;
    }
    if (cmd.type == CmdType::SCANREPORT) {
        if (!scanner.isActive()) publishScanReport(cmd.id);
        else { scanSecs = scanner.elapsedS(); publishScanReport(cmd.id); }
        return;
    }
    // A face command ends a running scan first (documented behaviour).
    if (scanner.isActive()) endScan(DEVICE_ID);
#else
    if (cmd.type == CmdType::SCAN || cmd.type == CmdType::SCANREPORT) {
        char ackBuf[96];
        snprintf_P(ackBuf, sizeof(ackBuf),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":false,\"cmd\":\"scan\",\"err\":\"disabled\"}"),
                   cmd.id);
        net.publishEvent(ackBuf);
        return;
    }
#endif

    // The model may only widen the local scan threshold for a fresh sample.
    if (cmd.sampleId || !strncmp(cmd.id, "ai-", 3)) {
#if ROBOT_ENABLED
        static uint16_t consumed = 0;
        if (!cmd.sampleId || cmd.sampleId != sampleId || consumed == sampleId ||
            millis() - sampledAt >= TELEMETRY_INTERVAL_MS || !cmd.ttlSeconds ||
            cmd.ttlSeconds > 5 || !nav.acceptAdvice(cmd.cautious)) return;
        consumed = sampleId;
        if (state.hasActiveTtl()) return; // don't replace local warnings
#else
        return;
#endif
    }

    // Apply the new emotion (StateManager handles TTL and display state).
    bool changed = state.applyEmotion(cmd.emotion, cmd.ttlSeconds);

    // Redraw even if not changed (idempotent -- server may resend retained).
    display.drawEmotion(state.displayEmotion());
    display.setConnectedDot(true);
    autoSlept = false;                             // a commanded face wins
    if (changed) {
#if VOICE_ENABLED
        if (cmd.emotion == Emotion::HAPPY) voice.happy();
        else buzzer.chimeFor(cmd.emotion);   // no-op when BUZZER_ENABLED 0
#else
        buzzer.chimeFor(cmd.emotion);   // only on real face change
#endif
    }

    // Publish acknowledgement event.
    char ackBuf[80];
    char emBuf[16];
    strncpy_P(emBuf, emotionToStringP(cmd.emotion), sizeof(emBuf));
    snprintf_P(ackBuf, sizeof(ackBuf),
               PSTR("{\"v\":1,\"id\":\"%s\",\"ok\":true,\"emotion\":\"%s\"}"),
               cmd.id, emBuf);
    net.publishEvent(ackBuf);

#if DEBUG_ENABLED
    if (changed) {
        Serial.print(F("[MSG] Emotion changed -> "));
        Serial.println(emBuf);
    } else {
        Serial.println(F("[MSG] Emotion confirmed (no change)"));
    }
#endif
}

// -- setup() ----------------------------------------------------------
// Called from WiFiMqttManager::atCmd() -- MUST NOT read Serial2!
void kukuNetIdle() {
    kukuFeed();
#if ROBOT_ENABLED
    nav.maintainPulses();
#endif
}

// Called during 20 ms servo pulse frames -- drains inbound +IPD only when MQTT is up.
void kukuServoIdle() {
    kukuFeed();
    if (net.isMqttConnected()) net.drainRx();
}

void setup() {
#if DEBUG_ENABLED
    Serial.begin(PC_BAUD);
    // Match ServoPulseTest: short wait so USB monitor catches boot markers.
    delay(800);
    Serial.print(F("\n[BOOT] Kuku Mega ")); Serial.println(F(KUKU_FW_VERSION));
    Serial.println(F("[BOOT] config.h: compiled OK"));
    Serial.print(F("[BOOT] FW ")); Serial.println(F(KUKU_FW_VERSION));
    Serial.print(F("[BOOT] Device ID: "));
    Serial.println(F(DEVICE_ID));
#endif

    // EARLY boot self-test (servo FIRST, PulseTest-identical, before tone/LCD/WiFi/MQTT).
#if ROBOT_ENABLED
    runBootSelfTestEarly();
    nav.attachForNav();
#endif

#if DEBUG_ENABLED
    // Boot buzzer test AFTER servo pulses; tone() uses Timer2 -- reclaim SERVO_PIN after.
    pinMode(BUZZER_PIN, OUTPUT);
    for (uint8_t i = 0; i < 3; i++) {
        tone(BUZZER_PIN, 2000 + i * 400, 150);
        delay(200);
    }
    noTone(BUZZER_PIN);
    servoClaimPin(SERVO_PIN);
    Serial.println(F("[BOOT] buzzer test D22 done; Timer2 COM2A/COM2B cleared for SERVO_PIN"));
#endif

    // Initialise hardware Serial2 for ESP-01.
    Serial2.begin(ESP_BAUD);
    // Give ESP-01 time to boot fully (matches MegaESP_Diagnostic proven timing).
    delay(3000);
    // Drain any ESP boot garbage before WiFiEspAT takes over.
    while (Serial2.available()) Serial2.read();

    // Bring up LCD and show splash / neutral face.
    buzzer.begin();
    loadSettings();     // load tempCalDeciC & IR settings BEFORE temp/ir begin()
    temp.begin();
#if SCANNER_ENABLED
    {
        bool sok = scanner.begin();
#if DEBUG_ENABLED
        Serial.print(F("[BOOT] NRF24 scanner: ")); Serial.println(sok ? F("OK") : F("NOT FOUND"));
#else
        (void)sok;
#endif
    }
#endif
    display.begin();
    display.setTemp(temp.tempC());
    display.setLight(temp.lightPct());
    display.drawEmotion(Emotion::NEUTRAL);
    display.setConnectedDot(false);

    // Initialise WiFi + MQTT manager (non-blocking; connection happens in loop()).
    randomSeed(analogRead(A2) ^ (micros() << 3));
#if IR_ENABLED
    ir.begin();
#endif
#if VOICE_ENABLED
    voice.begin();
    voice.boot();
#endif
#if ROBOT_ENABLED
    {
        IrProx* irp = nullptr;
        VoicePlayer* vp = nullptr;
#if IR_ENABLED
        irp = &ir;
#endif
#if VOICE_ENABLED
        vp = &voice;
#endif
        // AFMotor deferred; nav bit-bang on shield SERV_2 (SERVO_PIN).
        nav.begin(irp, vp, &display, &state, &buzzer);
        nav.attachForNav();
        servoClaimPin(SERVO_PIN);
        Serial.print(F("[BOOT] SERV_2 (D"));
        Serial.print((int)SERVO_PIN);
        Serial.println(F(") claimed; idle US pan OFF (use span|scan)"));
        Serial.println(F("[BOOT] ROBOT_AUTOSTART=0; MQTT mode/action or Serial robot 1 / manual / fwd"));
        Serial.println(F("[BOOT] D23=ground/cliff IR (nav assist); D28=TCRT cliff; US front obstacle"));
        Serial.println(F("[BOOT] desk: span|mtest|fwd|back|left/right|stop|scan|speed N|manual|auto|robot 1/0"));
        Buzzer::reclaimServoPin();
#if SERVO_BOOT_FORCE_PAN
    Serial.println(F("********** BOOT FORCE PAN **********"));
    nav.forceIdlePan();
    Serial.println(F("********** BOOT FORCE PAN DONE **********"));
#else
    Serial.println(F("[BOOT] SERVO boot FOV pan OFF - horn centered at 90 deg until span/scan"));
#endif
    Serial.println(F("********** BOOT MOTOR PROVE - OCR/OE (wheels need EXT_PWR) **********"));
    {
        bool mok = nav.proveMotorsPwm(400);
        g_bootSelfTest.motorsPwmOk = mok;
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        g_bootSelfTest.motorsOcr1 = (uint16_t)OCR1A; // after stop may be 0; prove logged earlier
        g_bootSelfTest.motorsOcr3 = (uint16_t)OCR3C;
#endif
        Serial.print(F("[BOOT] motors selftest => "));
        Serial.println(mok ? F("pwm_ok") : F("pwm_fail"));
    }
    Serial.println(F("********** BOOT MOTOR PROVE DONE **********"));
    }
#endif
    healthInitModules();

    // Finish analog self-test + Serial/LCD PASS/FAIL summary (before MQTT net.begin).
    {
        temp.sample();
#if LIGHT_ENABLED
        temp.sampleLight();
#endif
        runBootSelfTestAnalog(temp.tempC(), temp.isValid(), temp.lightRaw(), temp.lightValid());
        printBootSelfTestSummary();
        char stBuf[48];
        snprintf_P(stBuf, sizeof(stBuf),
                   PSTR("ST S%s U%s I%s|T%s L%s D%s"),
                   g_bootSelfTest.servoPinOk && g_bootSelfTest.servoFramesOk ? "P" : "F",
                   g_bootSelfTest.usOk ? "P" : "F",
                   g_bootSelfTest.irOk ? "P" : "F",
                   g_bootSelfTest.tcrtOk ? "P" : "F",
                   g_bootSelfTest.lm35Ok ? "P" : "F",
                   g_bootSelfTest.lightOk ? "P" : "F");
        // Brief PASS/FAIL strip, then force normal face BEFORE MQTT (CIPSTART must not pin ST..).
        display.say(stBuf, 3);
        Serial.print(F("[SELFTEST] LCD: "));
        Serial.println(stBuf);
        delay(2200);
        display.clearSay();
        display.drawEmotion(Emotion::NEUTRAL);
        display.setConnectedDot(false);
        Serial.println(F("[SELFTEST] LCD restored to normal UI"));
    }
    softWdtBegin();
    net.begin();

#if DEBUG_ENABLED
    Serial.println(F("[BOOT] Setup complete. Entering loop."));
#endif
}

// -- loop() -----------------------------------------------------------
void loop() {
    uint32_t now = millis();

#if ROBOT_ENABLED && DEBUG_ENABLED
    // USB Serial desk: robot 1/0, nav, mtest, span, fwd/back/left/right/stop, speed N, manual, auto
    while (Serial.available()) {
        static char sbuf[40];
        static uint8_t slen = 0;
        char c = (char)Serial.read();
        if (c == '\r') continue;
        if (c == '\n') {
            sbuf[slen] = 0;
            if (slen > 0) {
                if (!strcmp(sbuf, "robot 1") || !strcmp(sbuf, "robot on") || !strcmp(sbuf, "auto")) {
                    nav.setMode(RobotMode::AUTO);
                    Serial.println(F("[SERIAL] robot AUTO"));
                } else if (!strcmp(sbuf, "robot 0") || !strcmp(sbuf, "robot off") || !strcmp(sbuf, "off")) {
                    nav.setMode(RobotMode::OFF);
                    Serial.println(F("[SERIAL] robot OFF"));
                } else if (!strcmp(sbuf, "manual")) {
                    nav.setMode(RobotMode::MANUAL);
                    Serial.println(F("[SERIAL] robot MANUAL"));
                } else if (!strcmp(sbuf, "mtest") || !strcmp(sbuf, "motors")) {
                    nav.motorBenchTest(1500);
                    Serial.println(F("[SERIAL] mtest done; robot OFF"));
                } else if (!strcmp(sbuf, "center") || !strcmp(sbuf, "front")) {
                    Buzzer::reclaimServoPin();
                    nav.manualAction("center", 0, 0);
                    Serial.println(F("[SERIAL] servo centered at FRONT (90 deg)"));
                } else if (!strcmp(sbuf, "span") || !strcmp(sbuf, "servo")) {
                    Buzzer::reclaimServoPin();
                    nav.forceIdlePan();
                    Serial.println(F("[SERIAL] span done"));
                } else if (!strncmp(sbuf, "angle ", 6)) {
                    int deg = atoi(sbuf + 6);
                    if (deg < 0) deg = 0; if (deg > 180) deg = 180;
                    Buzzer::reclaimServoPin();
                    nav.smoothMoveTo((uint8_t)deg, "serial_angle");
                    Serial.print(F("[SERIAL] servo moved to angle ")); Serial.print(deg);
                    Serial.print(F(" deg (")); Serial.print(servoAngleToUs((uint8_t)deg));
                    Serial.println(F(" us)"));
                } else if (!strncmp(sbuf, "pulse ", 6)) {
                    int us = atoi(sbuf + 6);
                    if (us < 400) us = 400; if (us > 2600) us = 2600;
                    Buzzer::reclaimServoPin();
                    uint16_t avg = nav.testPulseUs((uint16_t)us, 600);
                    Serial.print(F("[SERIAL] pulse test us=")); Serial.print(us);
                    Serial.print(F(" avgMeas=")); Serial.println(avg);
                } else if (!strncmp(sbuf, "burst ", 6)) {
                    char dir[8] = {0};
                    int bdeg = 90;
                    int bdrv = 0;
                    sscanf(sbuf + 6, "%7s %d %d", dir, &bdeg, &bdrv);
                    bool isCcw = (!strcmp(dir, "ccw") || !strcmp(dir, "left") || !strcmp(dir, "l"));
                    Buzzer::reclaimServoPin();
#if SERVO_CONTINUOUS
                    int16_t delta = isCcw ? bdeg : -bdeg;
                    uint16_t drvUs = bdrv ? (uint16_t)bdrv : SERVO_CONT_DRIVE_US;
                    uint16_t frames = nav.testRotate(delta, drvUs);
                    Serial.print(F("[SERIAL] burst ")); Serial.print(isCcw ? F("CCW") : F("CW"));
                    Serial.print(F(" deg=")); Serial.print(bdeg);
                    Serial.print(F(" drvUs=")); Serial.print(drvUs);
                    Serial.print(F(" frames=")); Serial.println(frames);
#else
                    Serial.println(F("[SERIAL] burst is for continuous servo mode"));
#endif


                } else if (!strcmp(sbuf, "fwd") || !strcmp(sbuf, "back") || !strcmp(sbuf, "left") ||
                           !strcmp(sbuf, "right") || !strcmp(sbuf, "stop") || !strcmp(sbuf, "scan")) {
                    bool ok = nav.manualAction(sbuf, 0, 0);
                    Serial.print(F("[SERIAL] ")); Serial.print(sbuf);
                    Serial.println(ok ? F(" OK") : F(" FAIL (cliff?)"));
                } else if (!strncmp(sbuf, "speed ", 6)) {
                    int sp = atoi(sbuf + 6);
                    if (sp < 0) sp = 0; if (sp > 255) sp = 255;
                    nav.setSpeed((uint8_t)sp);
                    Serial.print(F("[SERIAL] speed=")); Serial.println(sp);
                } else if (!strcmp(sbuf, "nav")) {
                    Serial.print(F("[SERIAL] mode=")); Serial.print(nav.modeStr());
                    Serial.print(F(" en=")); Serial.print(nav.enabled() ? 1 : 0);
                    Serial.print(F(" st=")); Serial.print(nav.stateChar());
                    Serial.print(F(" cm=")); Serial.print(nav.distCm());
#if IR_ENABLED
                    Serial.print(F(" hole=")); Serial.print(nav.isHoleOrSpaceAtBottom() ? 1 : 0);
                    Serial.print(F(" irCliff=")); Serial.println(ir.rawCliff() ? 1 : 0);
#else
                    Serial.println();
#endif
                } else if (!strcmp(sbuf, "temp")) {
                    temp.sample(true);
                    display.setTemp(temp.tempC());
                    Serial.print(F("[SERIAL] tempC=")); Serial.print(temp.tempC(), 1);
                    Serial.print(F(" rawC=")); Serial.print(temp.rawTempC(), 1);
                    Serial.print(F(" calC=")); Serial.print(temp.calOffsetC(), 1);
                    Serial.print(F(" adc=")); Serial.println(temp.lastRawAdc());
                } else if (!strncmp(sbuf, "temp cal ", 9)) {
                    float actual = (float)atof(sbuf + 9);
                    int16_t deci = (int16_t)(actual >= 0.0f ? (actual * 10.0f + 0.5f) : (actual * 10.0f - 0.5f));
                    temp.calibrateToActualDeciC(deci);
                    saveSettings();
                    display.setTemp(temp.tempC());
                    Serial.print(F("[SERIAL] temp calibrated -> tempC=")); Serial.print(temp.tempC(), 1);
                    Serial.print(F(" rawC=")); Serial.print(temp.rawTempC(), 1);
                    Serial.print(F(" calC=")); Serial.println(temp.calOffsetC(), 1);
                } else if (!strncmp(sbuf, "temp offset ", 12)) {
                    float off = (float)atof(sbuf + 12);
                    int16_t deci = (int16_t)(off >= 0.0f ? (off * 10.0f + 0.5f) : (off * 10.0f - 0.5f));
                    temp.setCalDeciC(deci);
                    temp.sample(true);
                    saveSettings();
                    display.setTemp(temp.tempC());
                    Serial.print(F("[SERIAL] temp offset=")); Serial.print(temp.calOffsetC(), 1);
                    Serial.print(F(" tempC=")); Serial.println(temp.tempC(), 1);
                } else if (!strcmp(sbuf, "temp reset")) {
                    temp.setCalDeciC(0);
                    temp.sample(true);
                    saveSettings();
                    display.setTemp(temp.tempC());
                    Serial.print(F("[SERIAL] temp cal reset -> tempC=")); Serial.println(temp.tempC(), 1);
                } else {
                    Serial.println(F("[SERIAL] cmds: robot 1/0|manual|auto|off|nav|temp [cal C|offset C|reset]|mtest|span|center|front|angle N|pulse US|fwd|back|left|right|stop|scan|speed N"));
                }
            }
            slen = 0;
        } else if (slen + 1 < sizeof(sbuf)) {
            sbuf[slen++] = c;
        } else {
            slen = 0;
        }
    }
#endif

    // Drive the WiFi/MQTT state machine -------------------------------
#if ROBOT_ENABLED
    // Pulse train BEFORE WiFi AT delays so SERVO_PIN holds 50 Hz.
    nav.maintainPulses();
#endif
    net.loop();
    {
        static uint32_t lastEspWarnMs = 0;
        static bool espWarnShown = false;
        if (!net.isEspAlive()) {
            if (!espWarnShown || (now - lastEspWarnMs >= 15000UL)) {
                lastEspWarnMs = now;
                espWarnShown = true;
                char msg[28];
                strcpy_P(msg, PSTR("ESP NO 3.3V|CHECK MB102"));
                display.say(msg, 4);
#if DEBUG_ENABLED
                Serial.println(F("[ESP] NO 3.3V / no AT response (CHECK MB102)"));
#endif
            }
        } else if (espWarnShown) {
            espWarnShown = false;
            display.clearSay();
            display.drawEmotion(state.displayEmotion());
            display.setConnectedDot(net.isMqttConnected());
        }
    }

    // -- Buzzer sequencer + temperature sampling / telemetry ----------
    buzzer.loop();
    Buzzer::reclaimServoPin();  // tone duration ISR may finish later
#if VOICE_ENABLED
    voice.loop();
#endif
#if ROBOT_ENABLED
    nav.loop();
    {
        char nevt[96];
        if (nav.takeNavEvent(nevt, sizeof(nevt))) net.publishEvent(nevt);
    }
    {
        static uint32_t lastRbLcd = 0, lastRbLog = 0;
        if (now - lastRbLcd >= 500UL && !Serial2.available()) {
            lastRbLcd = now;
            uint16_t cm = nav.idlePing();
            display.setRobot(cm, nav.servoAngle(), nav.stateChar());
            if (now - lastRbLog >= 5000UL) { lastRbLog = now;
                Serial.print(F("[ROBOT] pingCm=")); Serial.print(cm); Serial.print(F(" servoCmd=")); Serial.print(nav.servoCmd());
                Serial.print(F(" st=")); Serial.print(nav.stateChar()); Serial.print(F(" en=")); Serial.println(nav.enabled() ? 1 : 0); }
        }
    }
#endif
#if SCANNER_ENABLED
    if (scanner.loop()) {
        endScan(DEVICE_ID);                        // timed scan finished
    } else if (scanner.isActive() && now - lastScanLcdMs >= SCAN_LCD_MS &&
               !Serial2.available()) {               // don't redraw while ESP data waits
        lastScanLcdMs = now;
        if (++scanFrameTick >= SCAN_FRAME_TICKS) {   // waterfall frame -> event
            scanFrameTick = 0;
            char* f = hbuf + 120;                    // 127 B frame text inside hbuf
            uint8_t n = scanner.buildFrame(f);
            char b[200];
            snprintf_P(b, sizeof(b), PSTR("{\"v\":1,\"scan\":\"frame\",\"t\":%u,\"n\":%u,\"d\":\"%s\"}"),
                       (unsigned)((now - scanStartMs) / 100UL), n, f);
            net.publishEvent(b);
        }
        uint8_t cols[84];
        scanner.buildColumns(cols, 84, DisplayRenderer::SCAN_H);
        display.drawScan(cols);
#if DEBUG_ENABLED
        uint8_t mi = 0;
        for (uint8_t i = 1; i < 84; i++) if (cols[i] > cols[mi]) mi = i;
        Serial.print(F("[SCAN] lcd sweeps=")); Serial.print(scanner.sweeps());
        Serial.print(F(" peakCol=")); Serial.print(mi);
        Serial.print(F(" (~ch ")); Serial.print((uint16_t)mi * 126 / 84);
        Serial.print(F(") h=")); Serial.println(cols[mi]);
#endif
    }
#endif
    uint8_t sensorFlags = 0;
    {
        uint8_t s = temp.loop();
        sensorFlags = s;
        if (s & 1) {
            display.setTemp(temp.tempC());
            checkTempAlert();
        }
        if (s & 2) {
            display.setLight(temp.lightPct());
            checkLight(now);
        }
    }
    if (net.isMqttConnected() && (now - lastTelemetryMs >= TELEMETRY_INTERVAL_MS)) {
        publishTelemetry();
    }

    // -- Notify StateManager of connection status changes -------------
    {
        static bool prevConnected = false;
        bool nowConnected = net.isMqttConnected();
        if (nowConnected && !prevConnected) {
            state.onMqttConnected();
            if (net.subscribedOk()) pendingReady = true;      // ready / reconnected
            int8_t wn = net.consumeWifiNotice();
            if (wn != 0) {
                char wb[112];
                snprintf_P(wb, sizeof(wb),
                           PSTR("{\"v\":1,\"cmd\":\"wifi\",\"evt\":\"%S\",\"ok\":%S,\"ssid\":\"%s\"}"),
                           wn > 0 ? PSTR("connected") : PSTR("fallback"),
                           wn > 0 ? PSTR("true") : PSTR("false"),
                           net.currentSsid());
                net.publishEvent(wb);
            }
            lastHbMs = now;
            lastTelemetryMs = now - TELEMETRY_INTERVAL_MS;   // send soon after connect
            display.drawEmotion(state.displayEmotion());
            display.setConnectedDot(true);
        } else if (!nowConnected && prevConnected) {
            state.onMqttDisconnected();
        }
        prevConnected = nowConnected;
    }

    // -- StateManager tick (TTL expiry, offline display delay) --------
    if (state.update()) {
        display.drawEmotion(state.displayEmotion());
        display.setConnectedDot(net.isMqttConnected());
    }

#if IR_ENABLED
    {
        bool paused = Serial2.available() > 16;
#if SCANNER_ENABLED
        paused = paused || scanner.isActive();
#endif
        uint8_t r = ir.loop(paused);
        if (r) {
            // r==1 ground present, r==2 cliff (lost ground). D23 under chassis, NOT front bumper.
            bool ground = (r == 1);
            display.setProx(ground);
            irPendingEvt = ground ? 1 : 0;
#if DEBUG_ENABLED
            Serial.print(F("[IR] D23 "));
            Serial.print(ground ? F("GROUND") : F("CLIFF"));
#if ROBOT_ENABLED
            Serial.print(F(" navEn="));
            Serial.print(nav.enabled() ? 1 : 0);
            Serial.print(F(" st="));
            Serial.print(nav.stateChar());
#endif
            Serial.println();
#endif
            // Never HAPPY/laugh on floor. Mute cliff tones when robot OFF / desk
            // open-air: tone() steals Timer2 -> COM2A/COM2B can kill SERVO_2/D10 horn.
            bool robotOn = false;
#if ROBOT_ENABLED
            robotOn = nav.enabled();
#endif
            if (!ground && irReact && robotOn && now - lastIrReactMs >= IR_REACT_COOLDOWN_MS &&
                state.getCurrentEmotion() == Emotion::NEUTRAL && !state.hasActiveTtl() && !display.inScan()) {
                lastIrReactMs = now ? now : 1;
                state.applyEmotion(Emotion::SURPRISED, 3);
                display.drawEmotion(state.displayEmotion());
#if VOICE_ENABLED
                voice.edge();
#else
                buzzer.beep(1200, 40);
#endif
            }
            Buzzer::reclaimServoPin();
        }
        if (irPendingEvt >= 0 && net.isMqttConnected() && millis() - lastIrEvtMs >= IR_EVENT_MIN_MS) {
            char b[140];
            snprintf_P(b, sizeof(b),
                       PSTR("{\"v\":1,\"type\":\"ground_ir\",\"state\":\"%S\",\"str\":%u,\"base\":%u}"),
                       irPendingEvt ? PSTR("ground") : PSTR("cliff"), ir.strength(), ir.baseline());
            if (net.publishEvent(b)) { lastIrEvtMs = millis(); irPendingEvt = -1; }
        }
    }
#endif
    healthLoop(sensorFlags);
    display.loop(!Serial2.available());

    // -- Update the connection dot indicator every 2s -----------------
    if (now - lastConnDotUpdate >= 2000UL) {
        lastConnDotUpdate = now;
        bool conn = net.isMqttConnected();
        if (conn != lastConnDotState) {
            lastConnDotState = conn;
            display.setConnectedDot(conn);
        }
    }
}
