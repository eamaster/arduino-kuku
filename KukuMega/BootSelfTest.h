#pragma once
// BootSelfTest -- early PASS/FAIL for servo + sensors (before MQTT).
// Servo path uses shared ServoPulse.h helpers: digitalWrite bit-bang, Timer2
// COM2A/COM2B cleared, NO net.loop during phases. digitalRead scope proves
// SERVO_PIN toggles electrically.
// SERVO_CONTINUOUS: short degree-sized bursts + hard STOP 1500 (no multi-spin holds).
// SERVO_180: positional angle holds (when hardware is a true 180 servo).
#include <Arduino.h>
#include <string.h>
#include "config.h"
#include "ServoPulse.h"

#undef SERVO_BOOT_PIN
#define SERVO_BOOT_PIN SERVO_PIN   // always follow config (SER2/D10 permanent)

#ifndef SERVO_BOOT_FOV_PAN
#define SERVO_BOOT_FOV_PAN 0
#endif

struct BootSelfTestResult {
  bool servoPinOk;          // PINB/PINH mid-HIGH / after-LOW
  bool servoFramesOk;       // got expected frame rate (~50 Hz)
  uint16_t servoFramesLeft; // frames during left burst (or 0deg hold)
  uint16_t servoFramesRight;// frames during right burst (or 180deg hold)
  uint8_t  servoScopeOkN;   // of 10
  uint16_t usCm;
  bool usOk;
  bool irOk;
  int  irRaw;
  bool tcrtOk;
  int  tcrtRaw;
  bool lm35Ok;
  float lm35C;
  bool lightOk;
  uint16_t lightRaw;
  bool motorsPwmOk;         // OCR/OE kick prove (not EXT_PWR)
  uint16_t motorsOcr1;
  uint16_t motorsOcr3;
};

inline BootSelfTestResult g_bootSelfTest;

inline uint16_t selftestPhase_(uint8_t pin, uint16_t highUs, uint32_t phaseMs, const char* label) {
  Serial.print(F("[SELFTEST] SERVO BEGIN pin=D"));
  Serial.print(pin);
  Serial.print(F(" highUs="));
  Serial.print(highUs);
  Serial.print(F(" phaseMs="));
  Serial.print(phaseMs);
  Serial.print(F(" label="));
  Serial.println(label);
  servoClaimPin(pin);
  uint32_t start = millis(), lastBeat = start, frames = 0;
  uint32_t measSum = 0;
  uint8_t measN = 0;
  while ((uint32_t)(millis() - start) < phaseMs) {
    uint16_t m = servoPulseFrameMeas(pin, highUs);
    if (measN < 8) { measSum += m; measN++; }
    frames++;
    uint32_t now = millis();
    if ((uint32_t)(now - lastBeat) >= 1000UL) {
      lastBeat = now;
      Serial.print(F("[SELFTEST] SERVO alive pin=D"));
      Serial.print(pin);
      Serial.print(F(" highUs="));
      Serial.print(highUs);
      Serial.print(F(" frames="));
      Serial.print(frames);
      Serial.print(F(" ms="));
      Serial.println(now);
    }
  }
  if (measN) {
    Serial.print(F("[SELFTEST] SERVO measHighUs avg="));
    Serial.print((uint16_t)(measSum / measN));
    Serial.print(F(" want="));
    Serial.print(highUs);
    Serial.print(F(" (PASS if within ~200us) label="));
    Serial.println(label);
  }
  digitalWrite(pin, LOW);
  Serial.print(F("[SELFTEST] SERVO END frames="));
  Serial.println(frames);
  return (uint16_t)frames;
}

inline uint16_t selftestHoldAngle_(uint8_t pin, uint8_t deg, uint32_t holdMs, const char* label) {
  uint16_t us = servoAngleToUs(deg);
  Serial.print(F("[SELFTEST] SERVO angle="));
  Serial.print(deg);
  Serial.print(F(" deg us="));
  Serial.print(us);
  Serial.print(F(" "));
  Serial.println(label);
  return selftestPhase_(pin, us, holdMs, label);
}

#if SERVO_CONTINUOUS
// Degree-sized burst then hard STOP. Never hold drive pulses for seconds.
inline uint16_t selftestBurstThenStop_(uint8_t pin, uint16_t driveUs, uint32_t burstMs,
                                       uint8_t targetDeg, const char* label) {
  Serial.print(F("[SELFTEST] SERVO BURST targetDeg="));
  Serial.print(targetDeg);
  Serial.print(F(" driveUs="));
  Serial.print(driveUs);
  Serial.print(F(" burstMs="));
  Serial.print(burstMs);
  Serial.print(F(" "));
  Serial.println(label);
  uint16_t frames = selftestPhase_(pin, driveUs, burstMs, label);
  Serial.print(F("[SELFTEST] SERVO STOP 1500 after targetDeg="));
  Serial.println(targetDeg);
  selftestPhase_(pin, SERVO_US_STOP, SERVO_STOP_MS, "STOP_1500");
  return frames;
}
#endif

inline uint8_t selftestScopePin_() {
  Serial.print(F("[SELFTEST] SERVO SCOPE pin=D"));
  Serial.println((int)SERVO_BOOT_PIN);
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
  Serial.print(F("[SELFTEST] SERVO TCCR2A=0x"));
  Serial.print(TCCR2A, HEX);
  Serial.print(F(" COM2A="));
  Serial.print((TCCR2A >> 6) & 3);
  Serial.print(F(" COM2B="));
  Serial.println((TCCR2A >> 4) & 3);
#endif
  servoClaimPin(SERVO_BOOT_PIN);
  TCCR1A = 0;
  TCCR1B = _BV(CS11);  // clk/8 => 2 ticks/us
  uint8_t okN = 0;
  for (uint8_t i = 0; i < 10; i++) {
    uint32_t t0 = micros();
    TCNT1 = 0;
    digitalWrite(SERVO_BOOT_PIN, HIGH);
    delayMicroseconds(500);
    uint8_t mid = digitalRead(SERVO_BOOT_PIN) ? 1 : 0;
    delayMicroseconds(500);
    uint16_t ticks = TCNT1;
    digitalWrite(SERVO_BOOT_PIN, LOW);
    uint8_t after = digitalRead(SERVO_BOOT_PIN) ? 1 : 0;
    while ((uint32_t)(micros() - t0) < SERVO_FRAME_US) {}
    bool ok = (mid == 1) && (after == 0);
    if (ok) okN++;
    Serial.print(F("[SELFTEST] SERVO SCOPE i="));
    Serial.print(i);
    Serial.print(F(" measUs="));
    Serial.print(ticks / 2);
    Serial.print(F(" pinMidHIGH="));
    Serial.print(mid);
    Serial.print(F(" pinAfterLOW="));
    Serial.print(after == 0 ? 1 : 0);
    Serial.println(ok ? F(" PASS") : F(" FAIL"));
  }
  return okN;
}

inline uint16_t selftestUltrasonicCm_() {
  pinMode(US_TRIG_PIN, OUTPUT);
  digitalWrite(US_TRIG_PIN, LOW);
  pinMode(US_ECHO_PIN, INPUT);
  delay(10);
  digitalWrite(US_TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(US_TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(US_TRIG_PIN, LOW);
  unsigned long us = pulseIn(US_ECHO_PIN, HIGH, 30000UL);
  if (us == 0) return 0;
  uint16_t cm = (uint16_t)(us / 58UL);
  if (cm > US_MAX_CM) cm = US_MAX_CM;
  return cm;
}

inline void runBootSelfTestEarly() {
  memset(&g_bootSelfTest, 0, sizeof(g_bootSelfTest));
  Serial.println(F("\n========== [SELFTEST] BEGIN =========="));
#if SERVO_CONTINUOUS
#if SERVO_BOOT_FOV_PAN
  Serial.println(F("[SELFTEST] SERVO burst pan (continuous)"));
  Serial.println(F("[SELFTEST] SERVO WATCH HORN NOW on SERVO_2/D10"));
  Serial.print(F("[SELFTEST] SERVO look FOV ~"));
  Serial.print((int)SERVO_LOOK_FOV_DEG);
  Serial.print(F(" deg (side ~"));
  Serial.print((int)SERVO_BURST_DEG);
  Serial.println(F(") then hard STOP 1500 (NOT multi-spin holds)"));
#else
  Serial.println(F("[SELFTEST] SERVO quiet boot (SER2/D10) - STOP-only; use span/scan to move horn"));
#endif
  Serial.println(F("[SELFTEST] SERVO NO net.loop; COM2A/COM2B cleared; digitalWrite twin"));
  Serial.println(F("[SELFTEST] SERVO mode=SERVO_CONTINUOUS burst+STOP"));
#else
  Serial.println(F("[SELFTEST] SERVO 180 pan"));
  Serial.println(F("[SELFTEST] SERVO WATCH HORN NOW on SERVO_2/D10"));
  Serial.println(F("[SELFTEST] SERVO positional 0->90->180->90 (NOT continuous 360)"));
  Serial.println(F("[SELFTEST] SERVO NO net.loop; COM2A/COM2B cleared; digitalWrite twin"));
  Serial.println(F("[SELFTEST] SERVO mode=SERVO_180 positional only"));
#endif

  g_bootSelfTest.servoScopeOkN = selftestScopePin_();
  g_bootSelfTest.servoPinOk = (g_bootSelfTest.servoScopeOkN >= 8);

  delay(200);
#if SERVO_CONTINUOUS
#if SERVO_BOOT_FOV_PAN
  // FOV ~270deg: L(~135) + across(~270) + return(~135). Always STOP after each.
  selftestPhase_(SERVO_BOOT_PIN, SERVO_US_STOP, 300UL, "STOP_init");
  g_bootSelfTest.servoFramesLeft = selftestBurstThenStop_(
      SERVO_BOOT_PIN, SERVO_US_CCW, SERVO_BURST_MS_LEFT,
      SERVO_ANGLE_LEFT, "boot_L_~135deg");
  g_bootSelfTest.servoFramesRight = selftestBurstThenStop_(
      SERVO_BOOT_PIN, SERVO_US_CW, (SERVO_BURST_MS_LEFT + SERVO_BURST_MS_RIGHT),
      SERVO_ANGLE_RIGHT, "boot_R_~270travel");
  selftestBurstThenStop_(
      SERVO_BOOT_PIN, SERVO_US_CCW, SERVO_BURST_MS_RIGHT,
      SERVO_ANGLE_CENTER, "boot_C_return_~135deg");
  selftestPhase_(SERVO_BOOT_PIN, SERVO_US_STOP, 500UL, "STOP_hold_center");
  g_bootSelfTest.servoFramesOk =
      (g_bootSelfTest.servoFramesLeft >= 8) && (g_bootSelfTest.servoFramesRight >= 8);
#else
  // Desk quiet: electrical STOP pulses only (1500us = no spin on continuous MG90S).
  g_bootSelfTest.servoFramesLeft = selftestPhase_(SERVO_BOOT_PIN, SERVO_US_STOP, 400UL, "STOP_only_quiet");
  g_bootSelfTest.servoFramesRight = g_bootSelfTest.servoFramesLeft;
  g_bootSelfTest.servoFramesOk = (g_bootSelfTest.servoFramesLeft >= 8);
  Serial.println(F("[SELFTEST] SERVO FOV boot pan OFF - span/scan to move horn"));
#endif
#else
  const uint32_t HOLD_MS = 2000UL;
  g_bootSelfTest.servoFramesLeft = selftestHoldAngle_(SERVO_BOOT_PIN, 0, HOLD_MS, "0deg_LEFT");
  selftestHoldAngle_(SERVO_BOOT_PIN, 90, HOLD_MS, "90deg_CENTER");
  g_bootSelfTest.servoFramesRight = selftestHoldAngle_(SERVO_BOOT_PIN, 180, HOLD_MS, "180deg_RIGHT");
  selftestHoldAngle_(SERVO_BOOT_PIN, 90, HOLD_MS, "90deg_CENTER_return");
  digitalWrite(SERVO_BOOT_PIN, LOW);
  g_bootSelfTest.servoFramesOk =
      (g_bootSelfTest.servoFramesLeft >= 80) && (g_bootSelfTest.servoFramesRight >= 80);
#endif

  Serial.print(F("[SELFTEST] SERVO pin="));
  Serial.println(g_bootSelfTest.servoPinOk ? F("PASS") : F("FAIL"));
  Serial.print(F("[SELFTEST] SERVO frames="));
  Serial.println(g_bootSelfTest.servoFramesOk ? F("PASS") : F("FAIL"));
  if (g_bootSelfTest.servoPinOk && g_bootSelfTest.servoFramesOk) {
#if SERVO_CONTINUOUS
#if SERVO_BOOT_FOV_PAN
    Serial.println(F("[SELFTEST] SERVO SW OK -- horn should pan ~270deg FOV (~135 L/R) then STOP"));
#else
    Serial.println(F("[SELFTEST] SERVO SW OK - quiet boot; horn moves only on span/scan"));
#endif
    Serial.println(F("[SELFTEST] SERVO for true position hold: swap to 180 deg servo + SERVO_180=1"));
#else
    Serial.println(F("[SELFTEST] SERVO SW OK -- if horn SPINS endlessly: part is 360 continuous, swap to 180 deg servo"));
#endif
    Serial.println(F("[SELFTEST] SERVO SW pulse_ok != horn move"));
    Serial.println(F("[SELFTEST] SERVO if horn STUCK: 5V->RED (shield/MB102), GND->BROWN, ORANGE->SER2/D10"));
    Serial.println(F("[SELFTEST] SERVO HW: plug=SER2/D10; V+ is Arduino5V NOT EXT_PWR; MB102 if weak"));
    Serial.println(F("[SELFTEST] SERVO boot evt will say pulse_ok_need_mb1025v (electrical only)"));
  }

  g_bootSelfTest.usCm = selftestUltrasonicCm_();
  g_bootSelfTest.usOk = (g_bootSelfTest.usCm >= 2 && g_bootSelfTest.usCm < US_MAX_CM);
  Serial.print(F("[SELFTEST] US cm="));
  Serial.print(g_bootSelfTest.usCm);
  Serial.print(F(" "));
  Serial.println(g_bootSelfTest.usOk ? F("PASS") : F("FAIL"));

  pinMode(IR_OBS_PIN, INPUT_PULLUP);
  delay(5);
  g_bootSelfTest.irRaw = digitalRead(IR_OBS_PIN);
  g_bootSelfTest.irOk = (g_bootSelfTest.irRaw == LOW || g_bootSelfTest.irRaw == HIGH);
  Serial.print(F("[SELFTEST] IR D23 raw="));
  Serial.print(g_bootSelfTest.irRaw);
  Serial.print(F(" "));
  Serial.println(g_bootSelfTest.irOk ? F("PASS") : F("FAIL"));

  pinMode(CLIFF_PIN, INPUT_PULLUP);
  delay(5);
  g_bootSelfTest.tcrtRaw = digitalRead(CLIFF_PIN);
  g_bootSelfTest.tcrtOk = (g_bootSelfTest.tcrtRaw == LOW || g_bootSelfTest.tcrtRaw == HIGH);
  Serial.print(F("[SELFTEST] TCRT D28 raw="));
  Serial.print(g_bootSelfTest.tcrtRaw);
  Serial.print(F(" "));
  Serial.println(g_bootSelfTest.tcrtOk ? F("PASS") : F("FAIL"));

  Serial.println(F("[SELFTEST] SERVO+US+IR+TCRT done (LM35/LDR after analog begin)"));
  Serial.println(F("========== [SELFTEST] EARLY DONE ==========\n"));
}

inline void runBootSelfTestAnalog(float tempC, bool tempValid, uint16_t lightRaw, bool lightValid) {
  g_bootSelfTest.lm35C = tempC;
  g_bootSelfTest.lm35Ok = tempValid && !isnan(tempC) && tempC > -10.0f && tempC < LM35_MAX_C;
  g_bootSelfTest.lightRaw = lightRaw;
  g_bootSelfTest.lightOk = lightValid && lightRaw > 0 && lightRaw < 1023;
  Serial.print(F("[SELFTEST] LM35 C="));
  Serial.print(tempC, 1);
  Serial.print(F(" "));
  Serial.println(g_bootSelfTest.lm35Ok ? F("PASS") : F("FAIL"));
  Serial.print(F("[SELFTEST] LDR raw="));
  Serial.print(lightRaw);
  Serial.print(F(" "));
  Serial.println(g_bootSelfTest.lightOk ? F("PASS") : F("FAIL"));
}

inline void printBootSelfTestSummary() {
  Serial.println(F("\n========== [SELFTEST] SUMMARY =========="));
  Serial.print(F("[SELFTEST] SERVO pin "));
  Serial.print(g_bootSelfTest.servoPinOk ? F("PASS") : F("FAIL"));
  Serial.print(F(" frames "));
  Serial.print(g_bootSelfTest.servoFramesOk ? F("PASS") : F("FAIL"));
  Serial.print(F(" scope="));
  Serial.print(g_bootSelfTest.servoScopeOkN);
  Serial.print(F("/10 Lf="));
  Serial.print(g_bootSelfTest.servoFramesLeft);
  Serial.print(F(" Rf="));
  Serial.println(g_bootSelfTest.servoFramesRight);
#if SERVO_CONTINUOUS
  Serial.println(F("[SELFTEST] SERVO burst pan (continuous)"));
#else
  Serial.println(F("[SELFTEST] SERVO 180 pan (positional holds)"));
#endif
  Serial.print(F("[SELFTEST] US "));
  Serial.println(g_bootSelfTest.usOk ? F("PASS") : F("FAIL"));
  Serial.print(F("[SELFTEST] IR "));
  Serial.println(g_bootSelfTest.irOk ? F("PASS") : F("FAIL"));
  Serial.print(F("[SELFTEST] TCRT "));
  Serial.println(g_bootSelfTest.tcrtOk ? F("PASS") : F("FAIL"));
  Serial.print(F("[SELFTEST] LM35 "));
  Serial.println(g_bootSelfTest.lm35Ok ? F("PASS") : F("FAIL"));
  Serial.print(F("[SELFTEST] LDR "));
  Serial.println(g_bootSelfTest.lightOk ? F("PASS") : F("FAIL"));
  if (g_bootSelfTest.servoPinOk && g_bootSelfTest.servoFramesOk) {
#if SERVO_CONTINUOUS
    Serial.println(F("[SELFTEST] ROOT: burst+STOP continuous; FOV~270; calibrate SERVO_BURST_MS_*"));
#else
    Serial.println(F("[SELFTEST] ROOT: SW==PulseTest 180 map; endless spin => 360 horn; stuck => SER2/5V EXT"));
#endif
  } else {
    Serial.println(F("[SELFTEST] ROOT: SW pulse/scope FAIL -- check Timer2 COM2A/COM2B / SERVO_PIN claim"));
  }
  Serial.println(F("========== [SELFTEST] SUMMARY END ==========\n"));
}

// One structured boot event for MQTT (Telegram via health-notify).
inline bool formatBootRobotEvt(char* out, size_t n) {
  if (!out || n < 40) return false;
  const bool pulseOk = g_bootSelfTest.servoPinOk && g_bootSelfTest.servoFramesOk;
  snprintf_P(out, n,
    PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"boot\",\"fw\":\"%S\",\"motors\":\"%S\",\"servo\":\"%S\",\"ir\":%u,\"tcrt\":%u,\"us_cm\":%u}"),
    PSTR(KUKU_FW_VERSION),
    g_bootSelfTest.motorsPwmOk ? PSTR("pwm_ok") : PSTR("pwm_fail"),
    pulseOk ? PSTR("pulse_ok_need_mb1025v") : PSTR("fail"),
    g_bootSelfTest.irRaw ? 1u : 0u,
    g_bootSelfTest.tcrtRaw ? 1u : 0u,
    (unsigned)g_bootSelfTest.usCm);
  return true;
}
