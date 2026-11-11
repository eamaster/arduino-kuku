// =====================================================================
// ServoPulse.h  --  Unified GPIO bit-bang servo pulse & Timer2 helper
//
// L293D Motor Shield v1 servo header routing on Arduino Mega:
//   - SERV_2 (SERVO_2) -> Mega D9  (PH6 / Timer2 OC2B)  [active ultrasonic pan]
//   - SER1   (SERVO_1) -> Mega D10 (PB4 / Timer2 OC2A)
//
// Why no Servo.h?
//   - Avoids hardware Timer5 / AFMotor Timer1/Timer3 ISR jitter with Serial2
//     115200 baud ESP-AT traffic.
//   - tone() on BUZZER_PIN (D22) uses Timer2, whose hardware compare outputs
//     live on D10 (OC2A) and D9 (OC2B).
//   - Clearing COM2A1:0 and COM2B1:0 in TCCR2A guarantees D9 and D10 remain
//     pure GPIO pins driven deterministically at 50 Hz (20,000 us frames),
//     and driving the pin LOW once settled prevents idle servo buzz/current.
// =====================================================================
#pragma once

#include <Arduino.h>
#include "config.h"

#ifndef SERVO_IDLE_HOOK
#define SERVO_IDLE_HOOK() do {} while (0)
#endif

static const uint32_t SERVO_FRAME_US = 20000UL;

// Disconnect Timer2 compare-match outputs from D10 (OC2A) and D9 (OC2B).
inline void servoReclaimTimer2() {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
    TCCR2A &= (uint8_t)~(_BV(COM2A1) | _BV(COM2A0) | _BV(COM2B1) | _BV(COM2B0));
#endif
}

// Single source for shield servo header -> AVR port mapping (D9 = PH6, D10 = PB4).
struct ServoPort {
    volatile uint8_t* port;
    volatile uint8_t* pinr;
    volatile uint8_t* ddr;
    uint8_t           mask;
};

inline bool servoPortOf(uint8_t pin, ServoPort& p) {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
    if (pin == 9)  { p = { &PORTH, &PINH, &DDRH, _BV(6) }; return true; }
    if (pin == 10) { p = { &PORTB, &PINB, &DDRB, _BV(4) }; return true; }
#endif
    (void)pin; (void)p;
    return false;
}

// Direct port write (no digitalWrite()/turnOffPWM overhead). PORTH is outside
// the bit-addressable I/O range, so the read-modify-write is made atomic.
inline void servoWritePinFast(uint8_t pin, uint8_t level) {
    ServoPort p;
    if (!servoPortOf(pin, p)) { digitalWrite(pin, level); return; }
    const uint8_t sreg = SREG;
    cli();
    if (level) *p.port |= p.mask; else *p.port &= (uint8_t)~p.mask;
    SREG = sreg;
}

// Reclaim Timer2 compare outputs and drive `pin` LOW as a clean GPIO output.
inline void servoClaimPin(uint8_t pin = SERVO_PIN) {
    servoReclaimTimer2();
    ServoPort p;
    if (servoPortOf(pin, p)) {
        *p.ddr |= p.mask;
        servoWritePinFast(pin, LOW);
        return;
    }
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
}

// Read digital pin state directly from AVR PINx without calling digitalRead()
// (avoids wiring_digital.c turnOffPWM side effects on timer-capable pins).
inline uint8_t servoReadPinFast(uint8_t pin = SERVO_PIN) {
    ServoPort p;
    if (servoPortOf(pin, p)) return (*p.pinr & p.mask) ? 1 : 0;
    return digitalRead(pin) ? 1 : 0;
}

// Map 0..180 degrees to SERVO_US_MIN..SERVO_US_MAX with safe physical clamping.
// Clamped to [SERVO_SAFE_MIN_DEG, SERVO_SAFE_MAX_DEG] (total sweep <= 120 deg << 270 deg)
// to prevent any 360 rotation or cable strain on the ultrasonic wiring.
inline uint16_t servoAngleToUs(uint8_t deg) {
#if defined(SERVO_SAFE_MIN_DEG) && defined(SERVO_SAFE_MAX_DEG)
    if (deg < SERVO_SAFE_MIN_DEG) deg = SERVO_SAFE_MIN_DEG;
    if (deg > SERVO_SAFE_MAX_DEG) deg = SERVO_SAFE_MAX_DEG;
#else
    if (deg > 180) deg = 180;
#endif
    return (uint16_t)(SERVO_US_MIN + ((uint32_t)deg * (SERVO_US_MAX - SERVO_US_MIN)) / 180UL);
}

// Emit one 50 Hz (20 ms) servo frame and return the measured HIGH pulse width (us).
// The HIGH phase ends on a micros() DEADLINE instead of delayMicroseconds():
// with delayMicroseconds() every Serial/Serial2/Timer0 ISR that fired during
// the pulse was ADDED to its width (boot Timer1 scope: 1500 -> ~1675 us while
// UART traffic was active), dragging CW pulses toward neutral/dead band.
// Interrupts stay enabled so ESP-01 Serial2 RX bytes are never dropped.
inline uint16_t servoPulseFrameMeas(uint8_t pin, uint16_t highUs) {
    const uint32_t t0 = micros();
    servoWritePinFast(pin, HIGH);
    const uint32_t tHi = micros();
    while ((uint32_t)(micros() - tHi) < highUs) {}
    servoWritePinFast(pin, LOW);
    const uint16_t measured = (uint16_t)(micros() - tHi);
    while ((uint32_t)(micros() - t0) < SERVO_FRAME_US) {
        if ((uint32_t)(micros() - t0) < (SERVO_FRAME_US - 500UL)) {
            SERVO_IDLE_HOOK();
        }
    }
    return measured;
}

// Emit one 50 Hz (20 ms) servo frame without needing the measured width.
inline void servoPulseFrame(uint8_t pin, uint16_t highUs) {
    (void)servoPulseFrameMeas(pin, highUs);
}

// Emit a clean 50 Hz pulse train for `durationMs`, then pull `pin` LOW so the
// servo draws zero idle holding current. Returns emitted frame count.
inline uint16_t servoRunPhase(uint8_t pin, uint16_t highUs, uint32_t durationMs,
                              uint16_t* avgMeasUsOut = nullptr) {
    servoClaimPin(pin);
    uint32_t start = millis();
    uint32_t measSum = 0;
    uint8_t measN = 0;
    uint16_t frames = 0;
    while ((uint32_t)(millis() - start) < durationMs) {
        uint16_t m = servoPulseFrameMeas(pin, highUs);
        if (measN < 8) {
            measSum += m;
            measN++;
        }
        frames++;
    }
    servoWritePinFast(pin, LOW);
    if (avgMeasUsOut) {
        *avgMeasUsOut = measN ? (uint16_t)(measSum / measN) : 0;
    }
    return frames;
}

// Move a 180-degree positional servo to `deg` and detach LOW after `holdMs`.
inline uint16_t servoMoveAngle(uint8_t pin, uint8_t deg, uint32_t holdMs = SERVO_HOLD_MS,
                               uint16_t* avgMeasUsOut = nullptr) {
    return servoRunPhase(pin, servoAngleToUs(deg), holdMs, avgMeasUsOut);
}

#if SERVO_CONTINUOUS
// Rotate a continuous-rotation servo by ~`deg` degrees using full-torque steps
// (+deg = CCW / toward SERVO_ANGLE_LEFT, -deg = CW / toward SERVO_ANGLE_RIGHT,
// matching positional mode where a larger pulse means a larger angle).
// Each step: SERVO_CONT_STEP_DRIVE_FRAMES at STOP +/- driveUs (full torque kick),
// then SERVO_CONT_STEP_REST_FRAMES at STOP (active brake) -> slow average speed.
// Ends with the pin LOW (zero idle current). Returns emitted frame count.
inline uint16_t servoContRotate(uint8_t pin, int16_t deg, uint16_t driveUs = SERVO_CONT_DRIVE_US) {
    const uint16_t absDeg = (uint16_t)(deg < 0 ? -deg : deg);
    const uint16_t steps  = (uint16_t)((absDeg + SERVO_CONT_DEG_PER_STEP / 2) / SERVO_CONT_DEG_PER_STEP);
    const uint16_t drivePulse = (deg > 0) ? (uint16_t)(SERVO_CONT_US_STOP + driveUs)
                                          : (uint16_t)(SERVO_CONT_US_STOP - driveUs);
    servoClaimPin(pin);
    uint16_t frames = 0;
    for (uint16_t s = 0; s < steps; s++) {
        for (uint8_t f = 0; f < SERVO_CONT_STEP_DRIVE_FRAMES; f++, frames++) servoPulseFrame(pin, drivePulse);
        for (uint8_t f = 0; f < SERVO_CONT_STEP_REST_FRAMES;  f++, frames++) servoPulseFrame(pin, SERVO_CONT_US_STOP);
    }
    servoWritePinFast(pin, LOW);
    return frames;
}
#endif
