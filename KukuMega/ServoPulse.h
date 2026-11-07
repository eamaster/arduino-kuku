// =====================================================================
// ServoPulse.h  --  Unified GPIO bit-bang servo pulse & Timer2 helper
//
// Why no Servo.h?
//   - Avoids hardware Timer5 / AFMotor Timer1/Timer3 ISR jitter with Serial2
//     115200 baud ESP-AT traffic.
//   - tone() on BUZZER_PIN (D22) uses Timer2, whose hardware compare outputs
//     live on D10 (PB4 / OC2A / shield SERVO_2) and D9 (PH6 / OC2B / SERVO_1).
//   - Clearing COM2A1:0 and COM2B1:0 in TCCR2A guarantees D10 and D9 remain
//     pure GPIO pins driven deterministically at 50 Hz (20,000 us frames).
// =====================================================================
#pragma once

#include <Arduino.h>
#include "config.h"

static const uint32_t SERVO_FRAME_US = 20000UL;

// Disconnect Timer2 compare-match outputs from D10 (OC2A) and D9 (OC2B).
inline void servoReclaimTimer2() {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
    TCCR2A &= (uint8_t)~(_BV(COM2A1) | _BV(COM2A0) | _BV(COM2B1) | _BV(COM2B0));
#endif
}

// Reclaim Timer2 compare outputs and drive `pin` LOW as a clean GPIO output.
inline void servoClaimPin(uint8_t pin = SERVO_PIN) {
    servoReclaimTimer2();
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
    if (pin == 9) {
        DDRH  |= _BV(6);
        PORTH &= (uint8_t)~_BV(6);
    } else if (pin == 10) {
        DDRB  |= _BV(4);
        PORTB &= (uint8_t)~_BV(4);
    }
#endif
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
}

// Map 0..180 degrees to SERVO_US_MIN..SERVO_US_MAX (for positional 180 servos).
inline uint16_t servoAngleToUs(uint8_t deg) {
    if (deg > 180) deg = 180;
    return (uint16_t)(SERVO_US_MIN + ((uint32_t)deg * (SERVO_US_MAX - SERVO_US_MIN)) / 180UL);
}

// Emit one 50 Hz (20 ms) servo frame and return the measured HIGH pulse width (us).
inline uint16_t servoPulseFrameMeas(uint8_t pin, uint16_t highUs) {
    uint32_t t0 = micros();
    digitalWrite(pin, HIGH);
    uint32_t tHi = micros();
    delayMicroseconds(highUs);
    digitalWrite(pin, LOW);
    uint16_t measured = (uint16_t)(micros() - tHi);
    while ((uint32_t)(micros() - t0) < SERVO_FRAME_US) {}
    return measured;
}

// Emit one 50 Hz (20 ms) servo frame without needing the measured width.
inline void servoPulseFrame(uint8_t pin, uint16_t highUs) {
    (void)servoPulseFrameMeas(pin, highUs);
}

