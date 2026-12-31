// =====================================================================
// WiFiMqttManager.h  —  Kuku Mega Wi-Fi Emotion Display
//
// Uses raw ESP-AT commands (proven with MegaESP_Diagnostic) for Wi-Fi
// and TCP, feeding a custom EspTcpClient (Arduino Client subclass) into
// PubSubClient for MQTT.  No WiFiEspAT library needed.
//
// AT command flow:
//   ATE0               — echo off
//   AT+CWMODE=1        — station only
//   AT+CWJAP=...       — join Wi-Fi
//   AT+CIPMODE=0       — normal TCP mode
//   AT+CIPMUX=0        — single connection
//   AT+CIPSTART=...    — TCP connect to MQTT broker
//   AT+CIPSEND=<n>     — send n bytes
//   +IPD,<n>:<data>    — receive n bytes
// =====================================================================

#pragma once

#include <Arduino.h>
#include <PubSubClient.h>
#include "config.h"
#include "secrets.h"
#include "Settings.h"
#include "Health.h"   // kukuFeed(), g_espLastRxMs
// Optional: keep servo pulses alive during blocking AT waits (defined in sketch).
void kukuNetIdle();


#ifndef MQTT_CLIENT_ID
#define MQTT_CLIENT_ID DEVICE_ID
#endif

// Forward declaration — defined in KukuMega.ino
void onMqttMessage(char* topic, uint8_t* payload, unsigned int length);

static const uint8_t TOPIC_BUF_LEN = 48;

// ── AT command timeout constants ──────────────────────────────────────
static const uint32_t AT_SHORT_MS  = 1000UL;
static const uint32_t AT_WIFI_MS   = 20000UL;  // join can take ~10-15 s
static const uint32_t AT_TCP_MS    = 5000UL;  // allow DNS + TCP handshake headroom
static const uint32_t AT_SEND_MS   = 5000UL;

#if DEBUG_ENABLED
// Never echo Wi-Fi passwords on the USB serial console.
static void debugAtTx(const char* cmd) {
    if (strncmp(cmd, "AT+CWJAP=", 9) == 0) {
        Serial.println(F("[AT TX] AT+CWJAP=\"<ssid>\",\"<hidden>\""));
    } else {
        Serial.print(F("[AT TX] "));
        Serial.println(cmd);
    }
}
#endif

// =====================================================================
// EspTcpClient — Arduino Client over raw Serial2 AT commands
// PubSubClient calls: connect(), write(), read(), available(), connected()
// =====================================================================
class EspTcpClient : public Client {
public:
    static const uint16_t RX_RING_SIZE = 512;
    static const size_t   CIPSEND_CHUNK_BYTES = 64;

    EspTcpClient()
        : _connected(false), _head(0), _tail(0),
          _ipdState(IPD_IDLE), _tagIdx(0), _ipdRemaining(0), _closedIdx(0),
          _ipdFrameStartHead(0), _ipdLastByteMs(0)
    {}

    // ── Connect TCP ───────────────────────────────────────────────────
    int connect(IPAddress ip, uint16_t port) override {
        char ipStr[16];
        snprintf(ipStr, sizeof(ipStr), "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
        return connect(ipStr, port);
    }

    int connect(const char* host, uint16_t port) override {
        // Reset state & ring buffer
        _connected = false;
        _head = _tail = 0;
        _ipdState = IPD_IDLE;
        _tagIdx = 0;
        _closedIdx = 0;
        _ipdFrameStartHead = 0;
        _ipdLastByteMs = 0;

        // Close any existing connection first (ERROR = already closed — ignore).
        atCmd("AT+CIPCLOSE", 1000, false);
        delay(150);
        while (Serial2.available()) Serial2.read();

        char cmd[80];
        snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%u", host, port);
        // Wait for CONNECT, then drain trailing OK so it cannot poison CIPSEND.
        bool ok = atCmd(cmd, AT_TCP_MS, true, "CONNECT");
        if (ok) {
            uint32_t drainUntil = millis() + 400UL;
            while (millis() < drainUntil) {
                while (Serial2.available()) Serial2.read();
            }
        }
        _connected = ok;
#if DEBUG_ENABLED
        Serial.print(F("[TCP] connect "));
        Serial.print(host);
        Serial.print(F(":"));
        Serial.print(port);
        Serial.print(F(" => "));
        Serial.println(ok ? F("OK") : F("FAIL"));
#endif
        return ok ? 1 : 0;
    }

    // ── Write (buffered CIPSEND) ──────────────────────────────────────
    size_t write(uint8_t b) override { return write(&b, 1); }

    size_t write(const uint8_t* buf, size_t size) override {
        if (!_connected || size == 0) return 0;

        bool gotPrompt = false;
        processSerial();
        checkIpdTimeout();
        for (uint8_t attempt = 0; attempt < 5 && !gotPrompt && _connected; attempt++) {
            if (attempt > 0) {
                delay(120);
                processSerial();
                checkIpdTimeout();
            }

            char cmd[24];
            snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%u", (unsigned)size);
            Serial2.print(cmd);
            Serial2.print(F("\r\n"));

            // Wait for '>' prompt, parsing any incoming +IPD bytes in the meantime.
            // Guard '>' and AT status tokens against binary/text inside +IPD frames.
            char early[48]; uint8_t ei = 0; early[0] = '\0';
            uint32_t t = millis();
            while (millis() - t < AT_SEND_MS) {
                kukuFeed();
                if (Serial2.available()) {
                    char c = (char)Serial2.read();
                    bool wasIpd = (_ipdState != IPD_IDLE);
                    if (!wasIpd && c == '>') {
                        gotPrompt = true;
                        break;
                    }
                    handleChar(c);
                    if (!wasIpd && _ipdState == IPD_IDLE) {
                        appendTail(early, sizeof(early), ei, c);
                        if (strstr(early, "ERROR") || strstr(early, "FAIL") ||
                            strstr(early, "busy") || strstr(early, "CLOSED")) {
                            break;
                        }
                    }
                } else {
                    checkIpdTimeout();
                }
            }
        }

        if (!gotPrompt) {
#if DEBUG_ENABLED
            Serial.println(F("[TCP] CIPSEND timeout waiting for >"));
#endif
            _connected = false;
            return 0;
        }

        // Pace payload in 64-byte chunks so ESP-01's 128-byte UART RX FIFO
        // never overflows without RTS/CTS flow control on >256 B packets.
        char resp[64]; uint8_t ri = 0; resp[0] = '\0';
        bool sendOk = false;
        bool sendFailed = false;
        size_t sent = 0;
        while (sent < size && !sendOk && !sendFailed) {
            size_t chunk = size - sent;
            if (chunk > CIPSEND_CHUNK_BYTES) chunk = CIPSEND_CHUNK_BYTES;
            Serial2.write(buf + sent, chunk);
            Serial2.flush();
            sent += chunk;
            if (sent < size) {
                uint32_t paceEnd = millis() + 2UL;
                while ((int32_t)(millis() - paceEnd) < 0) {
                    kukuFeed();
                    if (drainCipsendResp(resp, sizeof(resp), ri, sendOk, sendFailed)) break;
                }
            }
        }

        // Wait for SEND OK before returning.
        // Sliding control-only buffer ensures interleaved +IPD commands never hide "SEND OK".
        uint32_t t = millis();
        while (!sendOk && !sendFailed && (millis() - t < AT_SEND_MS)) {
            kukuFeed();
            if (Serial2.available()) {
                drainCipsendResp(resp, sizeof(resp), ri, sendOk, sendFailed);
            } else {
                checkIpdTimeout();
            }
        }

        if (!sendOk) {
#if DEBUG_ENABLED
            Serial.println(F("[TCP] CIPSEND missing SEND OK"));
#endif
            if (!sendFailed) {
                recoverStuckCipsend();
            }
            _connected = false;
            return 0;
        }
        return size;
    }

    // ── Read (+IPD streaming parser) ──────────────────────────────────
    int available() override {
        processSerial();
        return ringAvailable();
    }

    int read() override {
        processSerial();
        return ringPop();
    }

    int read(uint8_t* buf, size_t size) override {
        int n = 0;
        while (n < (int)size) {
            int b = read();
            if (b < 0) break;
            buf[n++] = (uint8_t)b;
        }
        return n;
    }

    int peek() override {
        processSerial();
        if (_head == _tail) return -1;
        return _ring[_tail];
    }

    void flush() override {}

    void stop() override {
        atCmd("AT+CIPCLOSE", 1000, false);
        _connected = false;
        _head = _tail = 0;
        _ipdState = IPD_IDLE;
        _tagIdx = 0;
        _ipdFrameStartHead = 0;
        _ipdLastByteMs = 0;
    }

    uint8_t connected() override {
        processSerial();
        return _connected ? 1 : 0;
    }

    operator bool() override { return _connected; }

private:
    enum IpdState : uint8_t {
        IPD_IDLE,
        IPD_LEN,
        IPD_DATA
    };

    bool     _connected;
    uint8_t  _ring[RX_RING_SIZE];
    uint16_t _head;
    uint16_t _tail;
    IpdState _ipdState;
    uint8_t  _tagIdx;
    uint16_t _ipdRemaining;
    uint8_t  _closedIdx;
    uint16_t _ipdFrameStartHead;
    uint32_t _ipdLastByteMs;

    uint16_t ringAvailable() const {
        if (_head >= _tail) return _head - _tail;
        return RX_RING_SIZE - (_tail - _head);
    }

    bool ringPush(uint8_t b) {
        uint16_t next = (_head + 1) % RX_RING_SIZE;
        if (next == _tail) return false;
        _ring[_head] = b;
        _head = next;
        return true;
    }

    int ringPop() {
        if (_head == _tail) return -1;
        uint8_t b = _ring[_tail];
        _tail = (_tail + 1) % RX_RING_SIZE;
        return b;
    }

public:
    // Feed one ESP byte through the +IPD/CLOSED parser (used by live AT queries).
    void feedChar(char c) { handleChar(c); }
    // Drop the TCP link without talking to the ESP (ESP is being reset).
    void abort() {
        _connected = false;
        _head = _tail = 0;
        _ipdState = IPD_IDLE;
        _tagIdx = 0;
        _ipdFrameStartHead = 0;
        _ipdLastByteMs = 0;
    }
private:
    static void appendTail(char* buf, uint8_t cap, uint8_t& len, char c) {
        if (len >= cap - 1) {
            memmove(buf, buf + 1, cap - 2);
            len = cap - 2;
        }
        buf[len++] = c;
        buf[len] = '\0';
    }

    // Drain available Serial2 bytes, feeding +IPD frames to ring buffer and control tokens to resp.
    bool drainCipsendResp(char* resp, uint8_t cap, uint8_t& ri, bool& sendOk, bool& sendFailed) {
        while (Serial2.available()) {
            char c = (char)Serial2.read();
            bool wasIpd = (_ipdState != IPD_IDLE);
            handleChar(c);
            if (!wasIpd && _ipdState == IPD_IDLE) {
                appendTail(resp, cap, ri, c);
                if (strstr(resp, "SEND OK")) {
                    sendOk = true;
                    return true;
                }
                if (strstr(resp, "SEND FAIL") || strstr(resp, "ERROR") ||
                    strstr(resp, "CLOSED")) {
                    sendFailed = true;
                    return true;
                }
            }
        }
        checkIpdTimeout();
        return false;
    }

    // Flush any bytes still awaited by an orphaned AT+CIPSEND before closing TCP.
    void recoverStuckCipsend() {
        char resp[64]; uint8_t ri = 0; resp[0] = '\0';
        bool sendOk = false, sendFailed = false;
        for (uint8_t i = 0; i < CIPSEND_CHUNK_BYTES; i++) {
            kukuFeed();
            Serial2.write((uint8_t)'\0');
            delay(1);
            if (drainCipsendResp(resp, sizeof(resp), ri, sendOk, sendFailed)) break;
        }
        atCmd("AT+CIPCLOSE", 1000, false);
    }

    void handleChar(char c) {
        g_espLastRxMs = millis();
        if (_ipdState == IPD_DATA) {
            _ipdLastByteMs = g_espLastRxMs;
            ringPush((uint8_t)c);
            if (--_ipdRemaining == 0) {
                _ipdState = IPD_IDLE;
                _tagIdx = 0;
            }
            return;
        }

        if (_ipdState == IPD_LEN) {
            _ipdLastByteMs = g_espLastRxMs;
            if (c >= '0' && c <= '9') {
                _ipdRemaining = _ipdRemaining * 10 + (c - '0');
                if (_ipdRemaining > RX_RING_SIZE - 8) {
                    _ipdState = IPD_IDLE;
                    _ipdRemaining = 0;
                    _tagIdx = 0;
                }
            } else if (c == ':') {
                if (_ipdRemaining > 0) {
                    _ipdState = IPD_DATA;
                    _ipdLastByteMs = g_espLastRxMs;
                } else {
                    _ipdState = IPD_IDLE;
                }
            } else {
                _ipdState = IPD_IDLE;
                _tagIdx = 0;
            }
            return;
        }

        // IPD_IDLE: look for "+IPD,"
        const char tag[] = "+IPD,";
        if (c == tag[_tagIdx]) {
            _tagIdx++;
            if (_tagIdx == 5) {
                _ipdState = IPD_LEN;
                _ipdRemaining = 0;
                _tagIdx = 0;
                _ipdFrameStartHead = _head;
                _ipdLastByteMs = g_espLastRxMs;
            }
        } else {
            _tagIdx = (c == '+') ? 1 : 0;
        }

        // Look for "CLOSED"
        const char closedTag[] = "CLOSED";
        if (c == closedTag[_closedIdx]) {
            _closedIdx++;
            if (_closedIdx == 6) {
                _connected = false;
                _closedIdx = 0;
#if DEBUG_ENABLED
                Serial.println(F("[TCP] CLOSED by remote"));
#endif
            }
        } else {
            _closedIdx = (c == 'C') ? 1 : 0;
        }
    }

    void checkIpdTimeout() {
        if (_ipdState != IPD_IDLE && !Serial2.available() &&
            (uint32_t)(millis() - _ipdLastByteMs) > 35UL) {
            // UART RX overrun truncated +IPD frame; rollback partial frame so AT control tokens ('>', 'SEND OK') are not swallowed.
            _head = _ipdFrameStartHead;
            _ipdState = IPD_IDLE;
            _ipdRemaining = 0;
            _tagIdx = 0;
        }
    }

    void processSerial() {
        while (Serial2.available()) {
            handleChar((char)Serial2.read());
        }
        checkIpdTimeout();
    }

    // ── Send AT command (used for connect / stop) ─────────────────────
    bool atCmd(const char* cmd, uint32_t waitMs,
               bool expectOk = true, const char* marker = nullptr) {
        while (Serial2.available()) Serial2.read();
#if DEBUG_ENABLED
        debugAtTx(cmd);
#endif
        Serial2.print(cmd);
        Serial2.print(F("\r\n"));

        char resp[96]; uint8_t ri = 0;
        uint32_t t = millis();
        while (millis() - t < waitMs && ri < sizeof(resp) - 1) {
            kukuFeed();
            kukuNetIdle();
            if (Serial2.available()) {
                resp[ri++] = (char)Serial2.read(); g_espLastRxMs = millis();
                resp[ri]   = '\0';
                if (expectOk && strstr(resp, "OK")) {
#if DEBUG_ENABLED
                    Serial.print(F("[AT RX OK] ")); Serial.println(resp);
#endif
                    return true;
                }
                if (marker && strstr(resp, marker)) {
#if DEBUG_ENABLED
                    Serial.print(F("[AT RX MARK] ")); Serial.println(resp);
#endif
                    return true;
                }
                if (strstr(resp, "ERROR")) return false;
                if (strstr(resp, "FAIL"))  return false;
            }
        }
        return false;
    }
};


// =====================================================================
// WiFiMqttManager — raw AT Wi-Fi + EspTcpClient + PubSubClient
// =====================================================================
class WiFiMqttManager {
public:
    enum WMState : uint8_t {
        WM_ESP_INIT = 0,
        WM_WIFI_CONNECTING,
        WM_WIFI_CONNECTED,
        WM_MQTT_CONNECTING,
        WM_MQTT_CONNECTED
    };

    WiFiMqttManager()
        : tcpClient(),
          mqttClient(tcpClient),
          wmState(WM_ESP_INIT),
          nextAttemptMs(0),
          backoffMs(RECONNECT_BASE_MS),
          mqttConnected_(false)
    {
        snprintf_P(topicCmd,       TOPIC_BUF_LEN, PSTR("%s/%s/command"),   MQTT_TOPIC_PREFIX, DEVICE_ID);
        snprintf_P(topicStatus,    TOPIC_BUF_LEN, PSTR("%s/%s/status"),    MQTT_TOPIC_PREFIX, DEVICE_ID);
        snprintf_P(topicEvent,     TOPIC_BUF_LEN, PSTR("%s/%s/event"),     MQTT_TOPIC_PREFIX, DEVICE_ID);
        snprintf_P(topicTelemetry, TOPIC_BUF_LEN, PSTR("%s/%s/telemetry"), MQTT_TOPIC_PREFIX, DEVICE_ID);
        snprintf_P(topicHealth,    TOPIC_BUF_LEN, PSTR("%s/%s/health"),    MQTT_TOPIC_PREFIX, DEVICE_ID);
    }

    void begin() {
        sanitizeField(WIFI_SSID, activeSsid_, sizeof(activeSsid_));
        sanitizeField(WIFI_PASSWORD, activePass_, sizeof(activePass_));
        sanitizeField(WIFI_SSID, fallbackSsid_, sizeof(fallbackSsid_));
        sanitizeField(WIFI_PASSWORD, fallbackPass_, sizeof(fallbackPass_));
        KukuWifiCreds saved;
        if (wifiCredsLoad(saved)) {
            sanitizeField(saved.ssid, activeSsid_, sizeof(activeSsid_));
            sanitizeField(saved.pass, activePass_, sizeof(activePass_));
        }
        initEsp(true);
        mqttClient.setServer(MQTT_HOST, MQTT_PORT);
        mqttClient.setCallback(onMqttMessage);
        mqttClient.setBufferSize(MQTT_PACKET_SIZE);
        mqttClient.setKeepAlive(MQTT_KEEPALIVE_S);

#if DEBUG_ENABLED
        Serial.println(F("[NET] WiFiMqttManager begin (raw AT mode)"));
        Serial.print(F("[NET] Target SSID: ")); Serial.println(activeSsid_);
        Serial.print(F("[NET] Cmd:       ")); Serial.println(topicCmd);
        Serial.print(F("[NET] Status:    ")); Serial.println(topicStatus);
        Serial.print(F("[NET] Event:     ")); Serial.println(topicEvent);
        Serial.print(F("[NET] Telemetry: ")); Serial.println(topicTelemetry);
        Serial.print(F("[NET] Health:    ")); Serial.println(topicHealth);
#endif
    }

    void loop() {
        uint32_t now = millis();
        switch (wmState) {
            case WM_ESP_INIT:
                if ((int32_t)(now - nextAttemptMs) >= 0) probeEspQuick();
                break;

            case WM_WIFI_CONNECTING:
                if (now >= nextAttemptMs) doJoinWifi();
                break;

            case WM_WIFI_CONNECTED:
                wmState = WM_MQTT_CONNECTING;
                break;

            case WM_MQTT_CONNECTING:
                if (now >= nextAttemptMs) doConnectMqtt();
                break;

            case WM_MQTT_CONNECTED:
                if (!mqttClient.connected()) {
                    doOnDisconnect();
                } else {
                    mqttClient.loop();
                }
                break;
        }
    }

    bool publishStatus(const char* payload) {
        if (!mqttClient.connected()) return false;
        return mqttClient.publish(topicStatus, payload, true);
    }
    bool publishEvent(const char* payload) {
        if (!mqttClient.connected()) return false;
        return mqttClient.publish(topicEvent, payload, false);
    }
    // Retained so the latest reading is always available on the broker.
    bool publishTelemetry(const char* payload) {
        if (!mqttClient.connected()) return false;
        return mqttClient.publish(topicTelemetry, payload, true);
    }

    bool publishHealth(const char* payload, bool retained) {
        if (!mqttClient.connected()) return false;
        return mqttClient.publish(topicHealth, payload, retained);
    }

    // Live AT+CWJAP? while MQTT is up: every byte is also fed to the TCP
    // parser so interleaved +IPD data is not lost. Returns true if the ESP
    // answered (liveness) and refreshes rssi()/wifiChannel().
    bool queryLinkLive() {
        tcpClient.available();                       // drain pending +IPD first
        Serial2.print(F("AT+CWJAP?\r\n"));
        char resp[120]; uint8_t ri = 0; resp[0] = '\0';
        bool answered = false;
        uint32_t t = millis();
        while (millis() - t < 2000UL) {
            kukuFeed();
            if (Serial2.available()) {
                char c = (char)Serial2.read();
                tcpClient.feedChar(c);
                if (ri < sizeof(resp) - 1) { resp[ri++] = c; resp[ri] = '\0'; }
                if (strstr(resp, "OK\r") || strstr(resp, "ERROR")) { answered = true; break; }
            }
        }
        if (answered) parseRssi(resp);
        return answered;
    }

    // AT+CWLAP while the MQTT TCP link stays open. Every byte also goes to
    // the +IPD parser; lines are parsed incrementally (no big buffer):
    //   +CWLAP:(<ecn>,"<ssid>",<rssi>,"<mac>",<ch>,...)
    // cb(ssid, ch, rssi, ecn) per AP. Returns AP count, -1 on ERROR/timeout.
    typedef void (*ApCb)(const char* ssid, uint8_t ch, int8_t rssi, uint8_t ecn);
    int listAps(ApCb cb) {
        tcpClient.available();
        Serial2.print(F("AT+CWLAP\r\n"));
        char line[96]; uint8_t li = 0;
        int count = 0;
        uint32_t t = millis();
        while (millis() - t < 12000UL) {
            kukuFeed();
            if (!Serial2.available()) continue;
            char c = (char)Serial2.read();
            tcpClient.feedChar(c);
            if (c == '\r') continue;
            if (c != '\n') { if (li < sizeof(line) - 1) line[li++] = c; continue; }
            line[li] = '\0'; li = 0;
            if (strcmp_P(line, PSTR("OK")) == 0) return count;
            if (strstr_P(line, PSTR("ERROR")) || strstr_P(line, PSTR("busy"))) return -1;
            if (strncmp_P(line, PSTR("+CWLAP:("), 8) != 0) continue;
            char* p = line + 8;
            uint8_t ecn = (uint8_t)atoi(p);
            p = strchr(p, '"'); if (!p) continue;
            char* ssid = ++p;
            char* q = strchr(p, '"'); if (!q) continue;
            *q = '\0'; p = q + 1;
            if (*p != ',') continue;
            int8_t rssi = (int8_t)atoi(++p);
            p = strchr(p, '"'); if (!p) continue;            // mac start
            p = strchr(p + 1, '"'); if (!p) continue;        // mac end
            if (*++p != ',') continue;
            uint8_t ch = (uint8_t)atoi(++p);
            for (char* s = ssid; *s; s++) if (*s < 0x20 || *s > 0x7e || *s == '"' || *s == '\\') *s = '?';
            if (strlen(ssid) > 24) ssid[24] = '\0';
            count++;
            cb(ssid, ch, rssi, ecn);
        }
        return -1;
    }

    // ESP went silent: soft-reset it (AT+RST; RST pin is not wired) and
    // re-run the whole ESP/Wi-Fi/MQTT bring-up.
    void resetEsp() {
        espResets_++;
        espAlive_ = false;
        tcpFailStreak_ = 0;
        tcpClient.abort();
        mqttConnected_ = false;
        subOk_ = false;
        Serial2.print(F("AT+RST\r\n"));
        wmState = WM_ESP_INIT;
        backoffMs = RECONNECT_BASE_MS;
        nextAttemptMs = millis() + 1500UL;
    }

    bool         isEspAlive()       const { return espAlive_; }

    void drainRx() { tcpClient.available(); }
    bool         subscribedOk()     const { return subOk_; }
    uint16_t     connectCount()     const { return connects_; }
    uint16_t     dropCount()        const { return drops_; }
    uint16_t     espResetCount()    const { return espResets_; }
    int8_t       rssi()             const { return rssi_; }
    uint32_t     wifiUpMs()         const { return wifiUpMs_; }
    bool         isMqttConnected()  const { return mqttConnected_; }
    uint8_t      wifiChannel()      const { return wifiCh_; }   // 0 = unknown
    const char*  currentSsid()      const { return activeSsid_; }
    int8_t       consumeWifiNotice() {
        int8_t n = wifiNotice_;
        wifiNotice_ = 0;
        return n;
    }
    void         switchWifi(const char* ssid, const char* pass, bool persistOnSuccess = true) {
        if (!ssid || !ssid[0]) return;
        if (activeSsid_[0]) {
            strncpy(fallbackSsid_, activeSsid_, sizeof(fallbackSsid_) - 1);
            fallbackSsid_[sizeof(fallbackSsid_) - 1] = '\0';
            strncpy(fallbackPass_, activePass_, sizeof(fallbackPass_) - 1);
            fallbackPass_[sizeof(fallbackPass_) - 1] = '\0';
        }
        sanitizeField(ssid, activeSsid_, sizeof(activeSsid_));
        sanitizeField(pass ? pass : "", activePass_, sizeof(activePass_));
        pendingWifiVerify_ = persistOnSuccess;
        wifiFailStreak_ = 0;
        wifiNotice_ = 0;
        wifiUpMs_ = 0;
        rssi_ = 0;
        wifiCh_ = 0;
        tcpClient.abort();
        mqttConnected_ = false;
        subOk_ = false;
        Serial2.print(F("AT+CWQAP\r\n"));
        delay(150);
        while (Serial2.available()) Serial2.read();
        wmState = WM_WIFI_CONNECTING;
        backoffMs = RECONNECT_BASE_MS;
        nextAttemptMs = millis() + 200UL;
    }
    const char*  getTopicCmd()      const { return topicCmd; }
    const char*  getTopicStatus()   const { return topicStatus; }
    const char*  getTopicEvent()    const { return topicEvent; }

private:
    EspTcpClient tcpClient;
    PubSubClient mqttClient;
    WMState      wmState;
    uint32_t     nextAttemptMs;
    uint32_t     backoffMs;
    bool         mqttConnected_;
    uint8_t      wifiCh_ = 0;
    char         activeSsid_[33]   = {0};
    char         activePass_[65]   = {0};
    char         fallbackSsid_[33] = {0};
    char         fallbackPass_[65] = {0};
    bool         pendingWifiVerify_ = false;
    uint8_t      wifiFailStreak_    = 0;
    int8_t       wifiNotice_        = 0;
    bool         espAlive_          = false;
    uint8_t      tcpFailStreak_     = 0;

    static void sanitizeField(const char* src, char* dst, size_t cap) {
        size_t j = 0;
        if (src) {
            for (size_t i = 0; src[i] && j + 1 < cap; i++) {
                char c = src[i];
                if (c >= 0x20 && c <= 0x7E && c != '"' && c != '\\') dst[j++] = c;
            }
        }
        dst[j] = '\0';
    }

    char topicCmd   [TOPIC_BUF_LEN];
    char topicStatus[TOPIC_BUF_LEN];
    char topicEvent [TOPIC_BUF_LEN];
    char topicTelemetry[TOPIC_BUF_LEN];
    char topicHealth[TOPIC_BUF_LEN];
    bool     subOk_    = false;
    uint16_t connects_ = 0;     // successful MQTT sessions (1 = first)
    uint16_t drops_    = 0;     // MQTT/TCP drops detected
    uint16_t espResets_ = 0;
    int8_t   rssi_     = 0;     // dBm, 0 = unknown
    uint32_t wifiUpMs_ = 0;     // millis() of first Wi-Fi association

    void markWifiUp() { if (!wifiUpMs_) wifiUpMs_ = millis() ? millis() : 1; }

    // +CWJAP:"ssid","bssid",<ch>,<rssi>
    void parseRssi(const char* resp) {
        const char* p = strstr(resp, "+CWJAP:");
        if (!p) return;
        uint8_t commas = 0;
        while (*p && commas < 3) { if (*p == ',') commas++; p++; }
        if (commas == 3 && (*p == '-' || isdigit(*p))) {
            int v = atoi(p);
            if (v < 0 && v > -128) rssi_ = (int8_t)v;
        }
    }

    // ── AT helper (instance method using Serial2) ──────────────────────
    // Returns true if response contains "OK" or marker within waitMs.
    // Captures a bit more of the response for debug when failing.
    bool sendAt(const char* cmd, uint32_t waitMs = AT_SHORT_MS,
                const char* marker = nullptr) {
        while (Serial2.available()) Serial2.read();
#if DEBUG_ENABLED
        debugAtTx(cmd);
#endif
        Serial2.print(cmd);
        Serial2.print(F("\r\n"));
        char resp[160]; uint8_t ri = 0; resp[0] = '\0';
        uint32_t t = millis();
        while (millis() - t < waitMs && ri < sizeof(resp) - 1) {
            kukuFeed();
            if (Serial2.available()) {
                resp[ri++] = (char)Serial2.read(); g_espLastRxMs = millis();
                resp[ri]   = '\0';
                if (strstr(resp, "OK")) {
#if DEBUG_ENABLED
                    Serial.print(F("[AT RX OK] ")); Serial.println(resp);
#endif
                    return true;
                }
                if (marker && strstr(resp, marker)) {
#if DEBUG_ENABLED
                    Serial.print(F("[AT RX MARK] ")); Serial.println(resp);
#endif
                    return true;
                }
                if (strstr(resp, "ERROR") || strstr(resp, "FAIL")) {
#if DEBUG_ENABLED
                    Serial.print(F("[AT RX ERR] ")); Serial.println(resp);
#endif
                    return false;
                }
            }
        }
#if DEBUG_ENABLED
        Serial.print(F("[AT RX TO] ")); Serial.println(resp);
#endif
        return false;
    }

    // True if ESP still reports an association (used to avoid needless rejoin).
    bool isWifiStillUp() {
        while (Serial2.available()) Serial2.read();
        Serial2.print(F("AT+CWJAP?\r\n"));
        char resp[120]; uint8_t ri = 0; resp[0] = '\0';
        uint32_t t = millis();
        while (millis() - t < 2000UL && ri < sizeof(resp) - 1) {
            kukuFeed();
            if (Serial2.available()) {
                resp[ri++] = (char)Serial2.read(); g_espLastRxMs = millis();
                resp[ri] = '\0';
                if (strstr(resp, "OK") || strstr(resp, "ERROR")) break;
            }
        }
        // Associated: +CWJAP:"ssid",...   Disassociated: No AP
        bool up = (strstr(resp, "+CWJAP:") != nullptr) &&
                  (strstr(resp, "No AP") == nullptr);
        if (up && activeSsid_[0]) {
            char expectedPat[40];
            snprintf(expectedPat, sizeof(expectedPat), "\"%s\"", activeSsid_);
            if (strstr(resp, expectedPat) == nullptr) up = false;
        }
        // +CWJAP:"ssid","bssid",<channel>,<rssi> -> remember AP channel.
        if (up) {
            const char* p = strstr(resp, "+CWJAP:");
            uint8_t commas = 0;
            while (*p && commas < 2) { if (*p == ',') commas++; p++; }
            if (commas == 2 && isdigit(*p)) wifiCh_ = (uint8_t)atoi(p);
            parseRssi(resp);
        }
#if DEBUG_ENABLED
        Serial.print(F("[NET] CWJAP? => "));
        Serial.println(up ? F("associated") : F("no AP"));
#endif
        return up;
    }

    void printStationIp() {
#if DEBUG_ENABLED
        while (Serial2.available()) Serial2.read();
        Serial2.print(F("AT+CIFSR\r\n"));
        char resp[120]; uint8_t ri = 0; resp[0] = '\0';
        uint32_t t = millis();
        while (millis() - t < 1500UL && ri < sizeof(resp) - 1) {
            kukuFeed();
            if (Serial2.available()) {
                resp[ri++] = (char)Serial2.read(); g_espLastRxMs = millis();
                resp[ri] = '\0';
                if (strstr(resp, "OK") || strstr(resp, "ERROR")) break;
            }
        }
        Serial.print(F("[NET] CIFSR: "));
        Serial.println(resp);
#endif
    }

    static void waitFeed(uint32_t ms) {
        uint32_t end = millis() + ms;
        while ((int32_t)(millis() - end) < 0) {
            kukuFeed();
            delay(10);
        }
    }

    // ── Lightweight non-blocking ESP-01 probe while in WM_ESP_INIT ───
    void probeEspQuick() {
        while (Serial2.available()) {
            Serial2.read();
            g_espLastRxMs = millis();
        }
        if (sendAt("AT", 250)) {
            initEsp(false);
        } else {
            espAlive_ = false;
            nextAttemptMs = millis() + 3000UL;
        }
    }

    // ── ESP initialisation (optional unstick + AT ping + mode) ───────
    void initEsp(bool tryUnstick = true) {
        // Drain boot garbage
        uint32_t end = millis() + 1200UL;
        while ((int32_t)(millis() - end) < 0) {
            kukuFeed();
            while (Serial2.available()) { Serial2.read(); g_espLastRxMs = millis(); }
            delay(20);
        }

        // Fast ping at 115200
        bool alive = false;
        for (uint8_t i = 0; i < 2 && !alive; i++) {
            alive = sendAt("AT", 500);
            if (!alive) waitFeed(100);
        }

        // Unstick ESP-01 if Mega reset while ESP remained mid-CIPSEND or passthrough.
        if (!alive && tryUnstick) {
#if DEBUG_ENABLED
            Serial.println(F("[ESP] Unstick: +++, flush CIPSEND, CIPCLOSE, RST"));
#endif
            waitFeed(1100);
            Serial2.print(F("+++"));
            Serial2.flush();
            waitFeed(1100);

            bool sawRx = false;
            for (uint16_t sent = 0; sent < 384 && !sawRx; sent += 32) {
                kukuFeed();
                for (uint8_t j = 0; j < 32; j++) Serial2.write((uint8_t)'\r');
                Serial2.flush();
                delay(5);
                if (Serial2.available()) sawRx = true;
            }
            while (Serial2.available()) { Serial2.read(); g_espLastRxMs = millis(); }
            Serial2.print(F("AT+CIPCLOSE\r\n"));
            Serial2.flush();
            waitFeed(100);
            sendAt("AT+RST", 1500);
            waitFeed(1200);
            while (Serial2.available()) { Serial2.read(); g_espLastRxMs = millis(); }

            alive = sendAt("AT", 600);
            if (!alive) {
                // Fallback probe at 9600 baud
                Serial2.begin(9600);
                waitFeed(200);
                while (Serial2.available()) Serial2.read();
                if (sendAt("AT", 600)) {
                    sendAt("AT+UART_DEF=115200,8,1,0,0", 2000);
                    waitFeed(600);
                    Serial2.begin(115200);
                    waitFeed(300);
                    alive = sendAt("AT", 600);
                } else {
                    Serial2.begin(115200);
                    waitFeed(200);
                }
            }
        }

        espAlive_ = alive;
#if DEBUG_ENABLED
        Serial.println(alive ? F("[ESP] AT OK") : F("[ESP] WARN: no AT response (power MB102 3.3V?)"));
#endif
        if (!alive) {
            wmState = WM_ESP_INIT;
            nextAttemptMs = millis() + 3000UL;
            return;
        }

        // Echo off + station mode + single connection + normal send mode
        sendAt("ATE0",         500);
        delay(100);
        sendAt("AT+CWMODE=1",  AT_SHORT_MS);
        delay(200);
        sendAt("AT+CIPMUX=0",  AT_SHORT_MS);
        delay(100);
        sendAt("AT+CIPMODE=0", AT_SHORT_MS);
        delay(100);
        // Prefer DHCP; some hotspots need this after previous static attempts.
        sendAt("AT+CWDHCP=1,1", AT_SHORT_MS);
        delay(200);
        while (Serial2.available()) Serial2.read();
        wmState = WM_WIFI_CONNECTING;
        nextAttemptMs = millis();
    }

    // ── Join Wi-Fi using AT+CWJAP ──────────────────────────────────────
    void doJoinWifi() {
#if DEBUG_ENABLED
        Serial.print(F("[NET] Joining Wi-Fi: "));
        Serial.println(activeSsid_);
#endif
        // If already associated to the target SSID, skip rejoin.
        if (!pendingWifiVerify_ && isWifiStillUp()) {
            printStationIp();
            wmState   = WM_WIFI_CONNECTED; markWifiUp();
            backoffMs = RECONNECT_BASE_MS;
            return;
        }

        char cmd[128];
        snprintf(cmd, sizeof(cmd),
                 "AT+CWJAP=\"%s\",\"%s\"", activeSsid_, activePass_);

        // AT+CWJAP response: WIFI CONNECTED\r\nWIFI GOT IP\r\n\r\nOK  (or FAIL)
        bool ok = sendAt(cmd, AT_WIFI_MS, "GOT IP");
        if (ok) {
            isWifiStillUp(); // refresh channel + RSSI for the joined AP
            printStationIp();
#if DEBUG_ENABLED
            Serial.println(F("[NET] Wi-Fi connected"));
#endif
            wifiFailStreak_ = 0;
            if (pendingWifiVerify_) {
                wifiCredsSave(activeSsid_, activePass_);
                pendingWifiVerify_ = false;
                wifiNotice_ = 1;
            }
            wmState   = WM_WIFI_CONNECTED; markWifiUp();
            backoffMs = RECONNECT_BASE_MS;
        } else {
#if DEBUG_ENABLED
            Serial.println(F("[NET] Wi-Fi join failed"));
#endif
            wifiFailStreak_++;
            // Safe fallback if a newly requested AP fails 3 attempts: restore previous or compile-time AP
            if (pendingWifiVerify_ && wifiFailStreak_ >= 3) {
                if (fallbackSsid_[0] && strcmp(activeSsid_, fallbackSsid_) != 0) {
                    strncpy(activeSsid_, fallbackSsid_, sizeof(activeSsid_) - 1);
                    activeSsid_[sizeof(activeSsid_) - 1] = '\0';
                    strncpy(activePass_, fallbackPass_, sizeof(activePass_) - 1);
                    activePass_[sizeof(activePass_) - 1] = '\0';
                } else {
                    sanitizeField(WIFI_SSID, activeSsid_, sizeof(activeSsid_));
                    sanitizeField(WIFI_PASSWORD, activePass_, sizeof(activePass_));
                }
                pendingWifiVerify_ = false;
                wifiFailStreak_ = 0;
                wifiNotice_ = -1;
                backoffMs = RECONNECT_BASE_MS;
#if DEBUG_ENABLED
                Serial.print(F("[NET] Reverting Wi-Fi AP to fallback: "));
                Serial.println(activeSsid_);
#endif
            }
            doScheduleRetry();
        }
    }

    // ── Connect MQTT ───────────────────────────────────────────────────
    void doConnectMqtt() {
        // Confirm Wi-Fi still up before opening TCP (hotspot may have dropped).
        if (!isWifiStillUp()) {
#if DEBUG_ENABLED
            Serial.println(F("[NET] Wi-Fi lost before MQTT — rejoining"));
#endif
            wmState = WM_WIFI_CONNECTING;
            doScheduleRetry();
            return;
        }

        if (!tcpClient.connect(MQTT_HOST, MQTT_PORT)) {
            tcpFailStreak_++;
#if DEBUG_ENABLED
            // Wi-Fi is associated here (checked above); this is MQTT TCP only.
            Serial.println(F("[NET] WiFi OK / MQTT TCP fail"));
            Serial.println(F("[NET] Hint: use LAN broker IP if ISP/router blocks 1883."));
            Serial.println(F("[NET] Retry MQTT only (Wi-Fi kept)."));
#endif
            if (tcpFailStreak_ >= 3) {
#if DEBUG_ENABLED
                Serial.println(F("[NET] 3x TCP fail -> resetEsp()"));
#endif
                tcpFailStreak_ = 0;
                resetEsp();
                return;
            }
            // Keep Wi-Fi; only retry MQTT/TCP. Rejoining every fail wastes time
            // and can rate-limit the hotspot (see serial_debug5/7).
            wmState = WM_MQTT_CONNECTING;
            doScheduleRetry();
            return;
        }
        tcpFailStreak_ = 0;

        char willMsg[64];
        snprintf_P(willMsg, sizeof(willMsg),
                   PSTR("{\"v\":1,\"id\":\"%s\",\"status\":\"offline\"}"), DEVICE_ID);

        // Use MQTT_CLIENT_ID for the broker session — NOT DEVICE_ID.
        // DEVICE_ID is only for topic paths. Sharing Client ID with MQTTX
        // causes "Session taken over (Code: 142)".
        // Support both authenticated brokers and anonymous brokers (e.g. broker.emqx.io).
        bool ok;
        if (MQTT_USER[0]) {
            ok = MQTT_PASSWORD[0] &&
                 mqttClient.connect(MQTT_CLIENT_ID, MQTT_USER, MQTT_PASSWORD, topicStatus, 0, true, willMsg);
        } else {
            ok = mqttClient.connect(MQTT_CLIENT_ID, nullptr, nullptr, topicStatus, 0, true, willMsg);
        }

        if (ok) {
            mqttConnected_ = true;
            wmState        = WM_MQTT_CONNECTED;
            backoffMs      = RECONNECT_BASE_MS;
#if DEBUG_ENABLED
            Serial.println(F("[NET] MQTT connected!"));
            Serial.print(F("[NET] Client ID: "));
            Serial.println(F(MQTT_CLIENT_ID));
#endif
            // Subscribe with QoS 0; clear any stale inbox by also accepting retained commands.
            subOk_ = mqttClient.subscribe(topicCmd, 0);
            connects_++;
            delay(150);
            char onMsg[64];
            snprintf_P(onMsg, sizeof(onMsg),
                       PSTR("{\"v\":1,\"id\":\"%s\",\"status\":\"online\"}"), DEVICE_ID);
            mqttClient.publish(topicStatus, onMsg, true);
        } else {
#if DEBUG_ENABLED
            Serial.print(F("[NET] MQTT fail rc="));
            Serial.println(mqttClient.state());
#endif
            tcpClient.stop();
            wmState = WM_MQTT_CONNECTING;
            doScheduleRetry();
        }
    }

    void doOnDisconnect() {
        mqttConnected_ = false;
        drops_++;
        // Prefer MQTT reconnect over full Wi-Fi rejoin when possible.
        wmState = WM_MQTT_CONNECTING;
#if DEBUG_ENABLED
        Serial.println(F("[NET] MQTT/TCP dropped. Reconnecting..."));
#endif
        doScheduleRetry();
    }

    void doScheduleRetry() {
        nextAttemptMs = millis() + backoffMs;
#if DEBUG_ENABLED
        Serial.print(F("[NET] Retry in "));
        Serial.print(backoffMs / 1000UL);
        Serial.println(F("s"));
#endif
        if (backoffMs < RECONNECT_MAX_MS / 2) backoffMs *= 2;
        else backoffMs = RECONNECT_MAX_MS;
    }
};
