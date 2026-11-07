/* =====================================================================
   EspNetProbe -- Gateway, DNS & MQTT TCP reachability probe on Serial2.
   Automatically uses KukuMega/secrets.h when compiled with `-I KukuMega`
   (never prints WIFI_PASSWORD or MQTT_PASSWORD on USB Serial), or uses
   ESP-01's flash-saved AP association and probes broker.emqx.io:1883.
   ===================================================================== */
#include <string.h>
#if __has_include("config.h")
#include "config.h"
#endif
#if __has_include("secrets.h")
#include "secrets.h"
#endif

#ifndef PC_BAUD
#define PC_BAUD 115200
#endif
#ifndef ESP_BAUD
#define ESP_BAUD 115200
#endif
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif
#ifndef MQTT_HOST
#define MQTT_HOST "broker.emqx.io"
#endif
#ifndef MQTT_PORT
#define MQTT_PORT 1883
#endif

static String sendCmd(const char* cmd, unsigned long waitMs) {
  while (Serial2.available()) Serial2.read();
  Serial2.print(cmd);
  Serial2.print(F("\r\n"));
  String r;
  unsigned long t = millis();
  while (millis() - t < waitMs) {
    while (Serial2.available()) r += (char)Serial2.read();
  }
  return r;
}

static void printClean(const String& r) {
  for (unsigned i = 0; i < r.length(); i++) {
    char c = r[i];
    if (c == '\r') continue;
    Serial.write(c);
  }
  if (r.length() == 0 || r[r.length() - 1] != '\n') Serial.println();
}

static bool hasOk(const String& r) { return r.indexOf("OK") >= 0; }

static bool hasConnect(const String& r) {
  if (r.indexOf("ALREADY CONNECT") >= 0) return true;
  if (r.indexOf("CONNECT FAIL") >= 0) return false;
  return r.indexOf("CONNECT") >= 0 && r.indexOf("FAIL") < 0;
}

static bool waitEspReady() {
  for (int i = 0; i < 6; i++) {
    sendCmd("AT+CIPCLOSE", 1000);
    String r = sendCmd("AT", 1200);
    Serial.print(F("[AT] ")); printClean(r);
    if (hasOk(r)) return true;
    delay(800);
  }
  sendCmd("AT+RST", 400);
  delay(3500);
  while (Serial2.available()) Serial2.read();
  String r = sendCmd("AT", 2000);
  Serial.print(F("[AT rst] ")); printClean(r);
  return hasOk(r);
}

static bool tryTcp(const char* label, const char* host, uint16_t port, unsigned long ms) {
  sendCmd("AT+CIPCLOSE", 1200);
  delay(200);
  char cmd[96];
  snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%u", host, (unsigned)port);
  Serial.print(F("[TEST] ")); Serial.print(label); Serial.print(' '); Serial.println(cmd);
  String r = sendCmd(cmd, ms);
  printClean(r);
  bool ok = hasConnect(r);
  Serial.println(ok ? F("[RESULT] OK") : F("[RESULT] FAIL"));
  sendCmd("AT+CIPCLOSE", 1200);
  delay(400);
  return ok;
}

void setup() {
  Serial.begin(PC_BAUD);
  Serial2.begin(ESP_BAUD);
  delay(2000);
  while (Serial2.available()) Serial2.read();
  Serial.println(F("=== EspNetProbe BEGIN ==="));
  if (!waitEspReady()) {
    Serial.println(F("FAIL ESP"));
    Serial.println(F("SUMMARY done"));
    return;
  }

  sendCmd("ATE0", 600);
  sendCmd("AT+CWMODE=1", 800);
  sendCmd("AT+CIPMUX=0", 1200);
  sendCmd("AT+CIPMODE=0", 800);
  sendCmd("AT+CWDHCP=1,1", 800);

  String r = sendCmd("AT+CWJAP?", 1500);
  if (strlen(WIFI_PASSWORD) > 0 && r.indexOf(WIFI_PASSWORD) >= 0) r.replace(WIFI_PASSWORD, "***");
  printClean(r);
  if (r.indexOf("+CWJAP:") < 0 && strlen(WIFI_SSID) > 0) {
    char jap[96];
    snprintf(jap, sizeof(jap), "AT+CWJAP=\"%s\",\"%s\"", WIFI_SSID, WIFI_PASSWORD);
    r = sendCmd(jap, 25000);
    if (strlen(WIFI_PASSWORD) > 0 && r.indexOf(WIFI_PASSWORD) >= 0) r.replace(WIFI_PASSWORD, "***");
    printClean(r);
  }

  r = sendCmd("AT+CIPSTA?", 2000);
  printClean(r);
  String gwStr = "";
  int gi = r.indexOf("gateway");
  if (gi >= 0) {
    int q1 = r.indexOf('"', gi);
    int q2 = q1 >= 0 ? r.indexOf('"', q1 + 1) : -1;
    if (q1 >= 0 && q2 > q1) {
      gwStr = r.substring(q1 + 1, q2);
      Serial.print(F("ESP_GATEWAY="));
      Serial.println(gwStr);
    }
  }
  r = sendCmd("AT+CIFSR", 1500);
  printClean(r);

  bool cfgOk  = tryTcp("CFG_MQTT", MQTT_HOST, MQTT_PORT, 12000);
  bool emqxOk = (strcmp(MQTT_HOST, "broker.emqx.io") == 0 && MQTT_PORT == 1883)
                  ? cfgOk
                  : tryTcp("EMQX_1883", "broker.emqx.io", 1883, 12000);
  bool gwOk   = gwStr.length() > 0 ? tryTcp("GW_80", gwStr.c_str(), 80, 5000) : false;
  bool cfOk   = tryTcp("CF_443", "1.1.1.1", 443, 8000);

  Serial.println(F("=== EspNetProbe END ==="));
  Serial.print(F("SUMMARY cfg_mqtt=")); Serial.print(cfgOk ? F("OK") : F("FAIL"));
  Serial.print(F(" emqx_1883="));       Serial.print(emqxOk ? F("OK") : F("FAIL"));
  Serial.print(F(" gw_80="));           Serial.print(gwOk ? F("OK") : F("FAIL"));
  Serial.print(F(" cf_443="));          Serial.println(cfOk ? F("OK") : F("FAIL"));
}

void loop() {}
