// =====================================================================
// ServoPulseTest -- Standalone MG90S servo diagnostic (NO Servo.h, NO AFMotor)
// Uses KukuMega/ServoPulse.h + config.h when `-I KukuMega` is passed, or
// built-in matching Timer2 reclaim + 50 Hz GPIO bit-bang frame defaults.
//
// Wiring (motors OFF / unused):
//   MG90S signal -> Mega D10 (shield SERVO_2 = SERVO_PIN, tested FIRST),
//                   then D9 (shield SERVO_1) as alternate check.
//   MG90S VCC    -> MB102 5V (preferred) or strong 5V rail
//   MG90S GND    -> common GND with Mega
// =====================================================================

#include <Arduino.h>
#if __has_include("config.h")
#include "config.h"
#endif

#ifndef PC_BAUD
#define PC_BAUD 115200
#endif
#ifndef SERVO_PIN
#define SERVO_PIN 10
#endif
#ifndef SERVO_US_CW
#define SERVO_US_CW 1000
#endif
#ifndef SERVO_US_STOP
#define SERVO_US_STOP 1500
#endif
#ifndef SERVO_US_CCW
#define SERVO_US_CCW 2000
#endif

#if __has_include("ServoPulse.h")
#include "ServoPulse.h"
#else
static const uint32_t SERVO_FRAME_US = 20000UL;
inline void servoClaimPin(uint8_t pin = SERVO_PIN) {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
  TCCR2A &= (uint8_t)~(_BV(COM2A1) | _BV(COM2A0) | _BV(COM2B1) | _BV(COM2B0));
  if (pin == 9)  { DDRH |= _BV(6); PORTH &= (uint8_t)~_BV(6); }
  if (pin == 10) { DDRB |= _BV(4); PORTB &= (uint8_t)~_BV(4); }
#endif
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
}
inline void servoPulseFrame(uint8_t pin, uint16_t highUs) {
  uint32_t t0 = micros();
  digitalWrite(pin, HIGH);
  delayMicroseconds(highUs);
  digitalWrite(pin, LOW);
  while ((uint32_t)(micros() - t0) < SERVO_FRAME_US) {}
}
#endif

static const uint8_t PIN_PRIMARY = SERVO_PIN;                  // D10 (SERVO_2)
static const uint8_t PIN_ALT     = (SERVO_PIN == 10) ? 9 : 10; // D9  (SERVO_1)
static const uint32_t PHASE_MS   = 5000UL;

static void runPhase(uint8_t pin, uint16_t highUs, uint32_t phaseMs, const char* label) {
  Serial.print(F("[PULSE] BEGIN pin=D"));
  Serial.print(pin);
  Serial.print(F(" highUs="));
  Serial.print(highUs);
  Serial.print(F(" phaseMs="));
  Serial.print(phaseMs);
  Serial.print(F(" label="));
  Serial.println(label);

  servoClaimPin(pin);
  uint32_t start = millis();
  uint32_t lastBeat = start;
  uint32_t frames = 0;
  while ((uint32_t)(millis() - start) < phaseMs) {
    servoPulseFrame(pin, highUs);
    frames++;
    uint32_t now = millis();
    if ((uint32_t)(now - lastBeat) >= 1000UL) {
      lastBeat = now;
      Serial.print(F("[PULSE] alive pin=D"));
      Serial.print(pin);
      Serial.print(F(" highUs="));
      Serial.print(highUs);
      Serial.print(F(" frames="));
      Serial.print(frames);
      Serial.print(F(" ms="));
      Serial.println(now);
    }
  }

  digitalWrite(pin, LOW);
  Serial.print(F("[PULSE] END   pin=D"));
  Serial.print(pin);
  Serial.print(F(" highUs="));
  Serial.print(highUs);
  Serial.print(F(" frames="));
  Serial.println(frames);
}

static void runPinSequence(uint8_t pin) {
  Serial.print(F("\n[PULSE] === SEQUENCE pin=D"));
  Serial.print(pin);
  Serial.println(F(" ==="));
  servoClaimPin(pin);
  delay(200);

  runPhase(pin, SERVO_US_CW,   PHASE_MS, "1.0ms_CW");
  runPhase(pin, SERVO_US_STOP, PHASE_MS, "1.5ms_STOP");
  runPhase(pin, SERVO_US_CCW,  PHASE_MS, "2.0ms_CCW");
  runPhase(pin, 1450,          3000UL,   "1.45ms_near_stop");
  runPhase(pin, 1550,          3000UL,   "1.55ms_near_stop");
  runPhase(pin, SERVO_US_STOP, 2000UL,   "1.5ms_STOP_final");

  digitalWrite(pin, LOW);
  Serial.print(F("[PULSE] === DONE pin=D"));
  Serial.print(pin);
  Serial.println(F(" (pin held LOW) ==="));
}

void setup() {
  Serial.begin(PC_BAUD);
  delay(800);
  Serial.println();
  Serial.println(F("[PULSE] ServoPulseTest bit-bang (Timer2 COM2A/COM2B cleared)"));
  Serial.println(F("[PULSE] Watch horn: 1.0ms / 1.5ms STOP / 2.0ms on primary SERVO_PIN, then alt pin"));

  servoClaimPin(PIN_PRIMARY);
  servoClaimPin(PIN_ALT);

  TCCR1A = 0;
  TCCR1B = _BV(CS11); // Timer1 clk/8 => 2 ticks/us
  Serial.print(F("[PULSE] SCOPE regs TCCR2A=0x")); Serial.print(TCCR2A, HEX);
  Serial.print(F(" COM2A=")); Serial.print((TCCR2A >> 6) & 3);
  Serial.print(F(" COM2B=")); Serial.println((TCCR2A >> 4) & 3);
  for (uint8_t i = 0; i < 10; i++) {
    uint32_t t0 = micros();
    TCNT1 = 0;
    digitalWrite(PIN_PRIMARY, HIGH);
    delayMicroseconds(500);
    uint8_t mid = digitalRead(PIN_PRIMARY) ? 1 : 0;
    delayMicroseconds(500);
    uint16_t ticks = TCNT1;
    digitalWrite(PIN_PRIMARY, LOW);
    uint8_t after = digitalRead(PIN_PRIMARY) ? 1 : 0;
    while ((uint32_t)(micros() - t0) < SERVO_FRAME_US) {}
    Serial.print(F("[PULSE] SCOPE i=")); Serial.print(i);
    Serial.print(F(" measUs=")); Serial.print(ticks / 2);
    Serial.print(F(" pinMidHIGH=")); Serial.print(mid);
    Serial.print(F(" pinAfterLOW=")); Serial.println(after == 0 ? 1 : 0);
  }

  Serial.print(F("\n********** WATCH HORN NOW on D"));
  Serial.print(PIN_PRIMARY);
  Serial.println(F(" (SERVO_2) **********"));
  runPinSequence(PIN_PRIMARY);

  Serial.print(F("\n[PULSE] Alternate pin D"));
  Serial.print(PIN_ALT);
  Serial.println(F(" sequence starts in 5 seconds..."));
  delay(5000);

  digitalWrite(PIN_PRIMARY, LOW);
  runPinSequence(PIN_ALT);

  Serial.println(F("\n[PULSE] ALL DONE. Re-upload KukuMega/KukuMega.ino to restore production firmware."));
}

void loop() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if ((uint32_t)(now - last) >= 3000UL) {
    last = now;
    Serial.print(F("[PULSE] idle (test finished) ms="));
    Serial.println(now);
  }
}
