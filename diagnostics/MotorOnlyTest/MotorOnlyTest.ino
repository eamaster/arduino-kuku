// MotorOnlyTest -- Standalone L293D shield M1/M2/M3/M4 PWM & terminal check
#include <AFMotor.h>
#include <avr/io.h>
#if __has_include("config.h")
#include "config.h"
#endif
#ifndef PC_BAUD
#define PC_BAUD 115200
#endif

AF_DCMotor m1(1);
AF_DCMotor m2(2);
AF_DCMotor m3(3);
AF_DCMotor m4(4);

static void rearmPWM() {
  TCCR1A = _BV(COM1A1) | _BV(WGM10);
  TCCR1B = _BV(WGM12) | _BV(CS11) | _BV(CS10); // ~976 Hz Fast PWM
  TCCR3A = _BV(COM3C1) | _BV(COM3A1) | _BV(WGM30);
  TCCR3B = _BV(WGM32) | _BV(CS31) | _BV(CS30); // ~976 Hz Fast PWM
  TCCR4A = _BV(COM4A1) | _BV(WGM40);
  TCCR4B = _BV(WGM42) | _BV(CS41) | _BV(CS40); // ~976 Hz Fast PWM
  DDRB |= _BV(5); // D11 M1
  DDRE |= _BV(5) | _BV(3); // D3 M2, D5 M4
  DDRH |= _BV(3); // D6 M3
}

static void dump(const char* tag) {
  Serial.print(F("[M] "));
  Serial.print(tag);
  Serial.print(F(" OE=")); Serial.print((PINH & _BV(4)) ? 1 : 0);
  Serial.print(F(" TCCR1A=0x")); Serial.print(TCCR1A, HEX);
  Serial.print(F(" TCCR3A=0x")); Serial.print(TCCR3A, HEX);
  Serial.print(F(" OCR1A=")); Serial.print(OCR1A);
  Serial.print(F(" OCR3C=")); Serial.println(OCR3C);
}

void allStop() {
  m1.run(RELEASE); m2.run(RELEASE); m3.run(RELEASE); m4.run(RELEASE);
  OCR1A = 0; OCR3C = 0;
}

void setup() {
  Serial.begin(PC_BAUD);
  delay(500);
  Serial.println(F("=== RIGHT WHEEL TEST 1.2 ==="));
  pinMode(MOTORENABLE, OUTPUT);
  digitalWrite(MOTORENABLE, LOW);
  m1.setSpeed(255); m2.setSpeed(255); m3.setSpeed(255); m4.setSpeed(255);
  allStop();
  rearmPWM();

  Serial.println(F("--- M2 RIGHT FWD 5s - WATCH RIGHT WHEEL ---"));
  rearmPWM(); OCR1A = 0; OCR3C = 255;
  m1.run(RELEASE); m3.run(RELEASE); m4.run(RELEASE);
  m2.run(FORWARD);
  dump("m2_fwd");
  delay(5000);

  Serial.println(F("--- M2 RIGHT BACK 5s - WATCH RIGHT WHEEL ---"));
  rearmPWM(); OCR1A = 0; OCR3C = 255;
  m2.run(BACKWARD);
  dump("m2_back");
  delay(5000);

  allStop();
  Serial.println(F("--- M3 FWD 3s (if right motor on M3 terminals) ---"));
  rearmPWM();
  m3.run(FORWARD);
  dump("m3_fwd");
  delay(3000);
  m3.run(RELEASE);

  Serial.println(F("--- M4 FWD 3s (if right motor on M4 terminals) ---"));
  rearmPWM();
  m4.run(FORWARD);
  dump("m4_fwd");
  delay(3000);
  m4.run(RELEASE);

  Serial.println(F("--- M1 LEFT FWD 2s (sanity) ---"));
  rearmPWM(); OCR1A = 255; OCR3C = 0;
  m1.run(FORWARD);
  dump("m1_sanity");
  delay(2000);

  allStop();
  dump("stop");
  Serial.println(F("=== DONE right-wheel test ==="));
}
void loop() { delay(1000); }
