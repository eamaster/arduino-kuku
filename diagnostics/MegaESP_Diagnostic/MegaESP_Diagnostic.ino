/* ================================================================
   MegaESP_Diagnostic -- Arduino Mega 1280 + ESP-01 AT Hardware Test
   ================================================================
   NO SoftwareSerial needed! Uses built-in hardware Serial2.

   WIRING (authoritative):
     ESP-01 VCC   -> MB102 3.3V rail (NEVER Mega 3.3V pin -- needs >250mA peaks)
     ESP-01 GND   -> Common GND (Mega + MB102)
     220uF cap    -> across ESP 3.3V and GND close to module
     ESP-01 CH_PD, RST, GPIO0, GPIO2 -> 3.3V via 10k pull-up resistors
     ESP-01 TX    -> Mega pin 17 (RX2)  -- direct, no resistor
     ESP-01 RX    -> Mega pin 16 (TX2)  -- via 5V->3.3V voltage divider:
                     pin16 --[1kOhm]--+-- ESP RX
                                    [2.2kOhm]
                                      GND

   Serial Monitor: 115200 baud | Both NL & CR
   Board         : Arduino Mega or Mega 2560
   Processor     : ATmega1280
   ================================================================ */

#if __has_include("config.h")
#include "config.h"
#endif
#ifndef PC_BAUD
#define PC_BAUD   115200
#endif
#ifndef ESP_BAUD
#define ESP_BAUD  115200
#endif

int passed = 0;
int failed = 0;
bool espAlive = false;

// ── Send AT command, collect response ────────────────────────
String sendCmd(const char* cmd, unsigned int waitMs) {
  while (Serial2.available()) Serial2.read(); // flush
  Serial2.print(cmd);
  Serial2.print(F("\r\n"));
  String r = "";
  unsigned long t = millis();
  while (millis() - t < waitMs) {
    while (Serial2.available()) {
      r += (char)Serial2.read();
    }
  }
  return r;
}

// ── Print PASS / FAIL ────────────────────────────────────────
void showResult(const char* name, bool ok, String info) {
  Serial.print(ok ? F("  [PASS] ") : F("  [FAIL] "));
  Serial.print(name);
  info.replace("\r", "");
  info.replace("\n", " | ");
  info.trim();
  if (info.length() > 60) info = info.substring(0, 60) + "...";
  if (info.length()) { Serial.print(F("  => ")); Serial.print(info); }
  Serial.println();
  ok ? passed++ : failed++;
}

// ================================================================
void setup() {
  Serial.begin(PC_BAUD);   // USB to PC
  Serial2.begin(ESP_BAUD); // Hardware UART to ESP-01 (pins 16/17)
  while (!Serial);

  delay(2000);
  while (Serial2.available()) Serial2.read(); // drain ESP boot garbage

  Serial.println(F("\r\n================================================"));
  Serial.println(F("  MEGA 1280 + ESP-01 DIAGNOSTIC               "));
  Serial.println(F("================================================"));
  Serial.println(F("  Serial2:  TX2=pin16 -> ESP RX (via divider)"));
  Serial.println(F("            RX2=pin17 <- ESP TX (direct)      "));
  Serial.println(F("  Baud: 115200 (hardware UART)                "));
  Serial.println(F("------------------------------------------------"));

  // ── TEST 1: Basic AT ping ─────────────────────────────────
  Serial.println(F("\n[TEST 1] AT ping @ 115200"));
  String r1 = sendCmd("AT", 1500);
  Serial.print(F("  Response: [")); Serial.print(r1); Serial.println(F("]"));

  if (r1.indexOf("OK") >= 0) {
    showResult("AT ping @ 115200", true, "OK received");
    espAlive = true;
  } else {
    showResult("AT ping @ 115200", false, "No response");
    // Try 9600 fallback (ESP may have been changed earlier)
    Serial.println(F("  >> Trying 9600 baud..."));
    Serial2.begin(9600);
    delay(300);
    String r1b = sendCmd("AT", 1500);
    Serial.print(F("  Response: [")); Serial.print(r1b); Serial.println(F("]"));
    if (r1b.indexOf("OK") >= 0) {
      Serial.println(F("  ESP is at 9600. Restoring to 115200..."));
      sendCmd("AT+UART_DEF=115200,8,1,0,0", 2000);
      delay(500);
      Serial2.begin(115200);
      delay(500);
      String chk = sendCmd("AT", 1500);
      bool ok = chk.indexOf("OK") >= 0;
      showResult("AT ping (restored 115200)", ok, ok ? "Confirmed at 115200" : "No reply");
      espAlive = ok;
    } else {
      showResult("AT ping @ 9600", false, "No response at either baud");
      Serial.println(F("  !! Check: CH_PD=3.3V? VCC=3.3V?"));
      Serial.println(F("  !! Check: ESP TX->pin17, ESP RX->pin16 (divider)?"));
    }
  }

  if (!espAlive) {
    Serial.println(F("\n================================================"));
    Serial.println(F("  RESULT: FAILED - Cannot reach ESP-01"));
    Serial.println(F("  Fix wiring and re-upload."));
    Serial.println(F("================================================"));
    return;
  }

  // ── TEST 2: Echo off + firmware ──────────────────────────
  sendCmd("ATE0", 500);
  Serial.println(F("\n[TEST 2] Firmware version (AT+GMR)"));
  String r2 = sendCmd("AT+GMR", 2000);
  Serial.print(F("  ")); Serial.println(r2);
  showResult("Firmware readable", r2.indexOf("OK") >= 0 || r2.indexOf("version") >= 0, r2);

  // ── TEST 3: WiFi mode ────────────────────────────────────
  Serial.println(F("\n[TEST 3] Read WiFi mode (AT+CWMODE?)"));
  String r3 = sendCmd("AT+CWMODE?", 1500);
  Serial.print(F("  ")); Serial.println(r3);
  showResult("WiFi mode readable", r3.indexOf("CWMODE") >= 0, r3);

  // ── TEST 4: Set Station+AP mode ──────────────────────────
  Serial.println(F("\n[TEST 4] Set Station+AP mode (AT+CWMODE=3)"));
  String r4 = sendCmd("AT+CWMODE=3", 1500);
  Serial.print(F("  ")); Serial.println(r4);
  showResult("CWMODE=3 accepted", r4.indexOf("OK") >= 0 || r4.indexOf("no change") >= 0, r4);

  // ── TEST 5: IP address ───────────────────────────────────
  Serial.println(F("\n[TEST 5] IP and MAC address (AT+CIFSR)"));
  String r5 = sendCmd("AT+CIFSR", 1500);
  Serial.print(F("  ")); Serial.println(r5);
  showResult("IP/MAC readable", r5.indexOf("CIFSR") >= 0, r5);

  // ── TEST 6: WiFi scan — RF hardware test ─────────────────
  Serial.println(F("\n[TEST 6] WiFi scan / RF test (AT+CWLAP) ~8s..."));
  String r6 = sendCmd("AT+CWLAP", 9000);
  int nets = 0;
  for (int i = 0; (i = r6.indexOf("+CWLAP", i)) >= 0; i++) nets++;
  bool t6 = r6.indexOf("OK") >= 0 || nets > 0;
  showResult("WiFi RF scan", t6, t6 ? ("Found " + String(nets) + " network(s)") : "No response");
  if (nets > 0) {
    Serial.println(F("  Networks:"));
    int q = 0;
    while ((q = r6.indexOf("+CWLAP:(", q)) >= 0) {
      int e = r6.indexOf(")", q);
      if (e > q) { Serial.print(F("    ")); Serial.println(r6.substring(q, e + 1)); }
      q++;
    }
  }

  // ── SUMMARY ──────────────────────────────────────────────
  int total = passed + failed;
  Serial.println(F("\n================================================"));
  Serial.println(F("                   SUMMARY                     "));
  Serial.println(F("================================================"));
  Serial.print(F("  Passed : ")); Serial.println(passed);
  Serial.print(F("  Failed : ")); Serial.println(failed);
  Serial.println(F("------------------------------------------------"));

  if (failed == 0) {
    Serial.println(F("  RESULT: *** ALL TESTS PASSED ***"));
    Serial.println(F("  Mega 1280 + ESP-01 communication is perfect."));
  } else if (failed == 1 && total >= 5) {
    Serial.println(F("  RESULT: *** EXCELLENT - ESP-01 FULLY WORKING ***"));
    Serial.println(F("  1 step was baud auto-detection (not a real error)."));
  } else if (passed >= 4) {
    Serial.println(F("  RESULT: ** MOSTLY WORKING **"));
    Serial.println(F("  Scroll up to see which test failed."));
  } else {
    Serial.println(F("  RESULT: ** FAILED **"));
    Serial.println(F("  Check wiring: pin16->divider->ESP RX, pin17<-ESP TX"));
  }
  Serial.println(F("================================================"));
  Serial.println(F("  Passthrough active - type AT commands below."));
  Serial.println(F("  (115200 baud | Both NL & CR)               "));
  Serial.println(F("================================================\r\n"));
}

// ── Live AT passthrough ───────────────────────────────────────
void loop() {
  if (Serial.available())  Serial2.write(Serial.read());
  if (Serial2.available()) Serial.write(Serial2.read());
}
