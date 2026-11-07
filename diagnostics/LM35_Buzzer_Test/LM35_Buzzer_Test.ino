// LM35 + passive buzzer hardware diagnostic for Arduino Mega 1280.
// Uses KukuMega/config.h when `-I KukuMega` is passed, or matching defaults
// (LM35_PIN = A0, BUZZER_PIN = D22; never D8, which is shield MOTORDATA).
#if __has_include("config.h")
#include "config.h"
#endif
#if __has_include("ServoPulse.h")
#include "ServoPulse.h"
#else
inline void servoReclaimTimer2() {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
  TCCR2A &= (uint8_t)~(_BV(COM2A1) | _BV(COM2A0) | _BV(COM2B1) | _BV(COM2B0));
#endif
}
#endif

#ifndef PC_BAUD
#define PC_BAUD 115200
#endif
#ifndef LM35_PIN
#define LM35_PIN A0
#endif
#ifndef BUZZER_PIN
#define BUZZER_PIN 22
#endif
#ifndef REF_SETTLE_MS
#define REF_SETTLE_MS 50UL
#endif

static long avgRaw(int n) {
  long s = 0;
  for (int i = 0; i < n; i++) {
    s += analogRead(LM35_PIN);
    delay(5);
  }
  return s / n;
}

static void settle() {
  for (int i = 0; i < 10; i++) {
    analogRead(LM35_PIN);
    delay(10);
  }
}

void setup() {
  Serial.begin(PC_BAUD);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  servoReclaimTimer2();
  delay(1500);
  Serial.println(F("\n=== LM35 + Buzzer Diagnostic (D22 / A0) ==="));

  analogReference(DEFAULT);
  settle();
  long r5 = avgRaw(16);
  Serial.print(F("[CROSS-CHECK 5V ref] raw=")); Serial.print(r5);
  Serial.print(F(" mV=")); Serial.print(r5 * 5000.0 / 1023, 1);
  Serial.print(F(" tempC=")); Serial.println(r5 * 500.0 / 1023, 1);

  Serial.println(F("[BUZZER] Phase 1: DC pulse (D22 HIGH 300ms)"));
  digitalWrite(BUZZER_PIN, HIGH); delay(300); digitalWrite(BUZZER_PIN, LOW);
  delay(1000);
  Serial.println(F("[BUZZER] Phase 2: PASSIVE tone 2000Hz 300ms"));
  tone(BUZZER_PIN, 2000, 300);
  servoReclaimTimer2();
  delay(500);
  Serial.println(F("[BUZZER] Phase 3: PASSIVE tone 1000Hz 300ms"));
  tone(BUZZER_PIN, 1000, 300);
  servoReclaimTimer2();
  delay(500);
  noTone(BUZZER_PIN);
  digitalWrite(BUZZER_PIN, LOW);
  servoReclaimTimer2();
  Serial.println(F("[BUZZER] Done"));

  analogReference(INTERNAL1V1);
  delay(REF_SETTLE_MS);
  settle();
  Serial.println(F("[LM35] INTERNAL1V1 ref, 16-sample avg, every 1s"));
}

void loop() {
  long r = avgRaw(16);
  Serial.print(F("raw=")); Serial.print(r);
  Serial.print(F(" mV=")); Serial.print(r * 1100.0 / 1023, 1);
  Serial.print(F(" tempC=")); Serial.println(r * 110.0 / 1023, 2);
  delay(1000);
}
