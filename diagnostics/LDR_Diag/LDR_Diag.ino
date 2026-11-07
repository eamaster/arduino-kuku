// LDR_Diag: raw A0..A3 with DEFAULT ref, then ADC reference-switch settling test.
#if __has_include("config.h")
#include "config.h"
#endif
#ifndef PC_BAUD
#define PC_BAUD 115200
#endif
#ifndef LM35_PIN
#define LM35_PIN A0
#endif
#ifndef LIGHT_PIN
#define LIGHT_PIN A1
#endif
#ifndef REF_SETTLE_MS
#define REF_SETTLE_MS 50UL
#endif

void setup() {
  Serial.begin(PC_BAUD);
  delay(1000);
  Serial.println(F("\n=== LDR_Diag ==="));
  analogReference(DEFAULT);
  for (int i = 0; i < 20; i++) analogRead(LIGHT_PIN);
  delay(20);
}

static void settleTest(uint8_t ref, const __FlashStringHelper* name, uint8_t pin) {
  analogReference(ref);
  Serial.print(F("[SETTLE] -> ")); Serial.print(name); Serial.print(F(" pin A")); Serial.print(pin - A0);
  Serial.print(F(" reads(t_us): "));
  unsigned long t0 = micros();
  for (int i = 0; i < 40; i++) {
    int v = analogRead(pin);
    if (i < 12 || i % 4 == 0) {
      Serial.print(v); Serial.print('('); Serial.print(micros() - t0); Serial.print(F(") "));
    }
  }
  Serial.println();
}

static unsigned long start = millis();
static bool settleDone = false;

void loop() {
  if (millis() - start < 30000UL) {
    analogReference(DEFAULT);
    Serial.print(F("A0=")); Serial.print(analogRead(A0));
    Serial.print(F(" A1=")); analogRead(LIGHT_PIN); Serial.print(analogRead(LIGHT_PIN));
    Serial.print(F(" A2=")); Serial.print(analogRead(A2));
    Serial.print(F(" A3=")); Serial.println(analogRead(A3));
    delay(500);
  } else if (!settleDone) {
    settleDone = true;
    analogReference(DEFAULT);
    for (int i = 0; i < 20; i++) analogRead(LIGHT_PIN);
    delay(REF_SETTLE_MS);
    settleTest(INTERNAL1V1, F("INTERNAL1V1"), LM35_PIN);
    delay(100);
    settleTest(DEFAULT, F("DEFAULT"), LIGHT_PIN);
    delay(100);
    settleTest(INTERNAL1V1, F("INTERNAL1V1"), LM35_PIN);
    Serial.println(F("=== done ==="));
  }
}
