// =====================================================================
// Motors.h -- L293D Motor Shield (Adafruit Motor Shield v1 / AFMotor)
// Two TT DC motors on M1 (left) and M2 (right).
// Shield owns D3,D4,D5,D6,D7,D8,D11,D12. Power from EXT_PWR; PWR jumper OFF.
// Requires library: "Adafruit Motor Shield library" (AFMotor).
// Soft ramp: accel/decel over MOTOR_RAMP_MS so starts are not jerky.
// CRITICAL: AF_DCMotor constructed lazily in ensureBegun() AFTER runBootSelfTestEarly().
// =====================================================================
#pragma once
#include <Arduino.h>
#include <AFMotor.h>
#include "config.h"

#ifndef MOTOR_RAMP_MS
#define MOTOR_RAMP_MS 150
#endif
#ifndef MOTOR_RAMP_STEP
#define MOTOR_RAMP_STEP 25
#endif

class ChassisMotors {
public:
    ChassisMotors() : left_(nullptr), right_(nullptr),
                      speed_(MOTOR_SPEED_DEFAULT), curPwm_(0), targetPwm_(0),
                      dirL_(RELEASE), dirR_(RELEASE),
                      running_(false), lastRampMs_(0) {}

    void begin() { /* deferred */ }

    void ensureBegun() {
        if (left_) return;
        static AF_DCMotor leftM(1);
        static AF_DCMotor rightM(2);
        left_ = &leftM;
        right_ = &rightM;
        left_->setSpeed(0);
        right_->setSpeed(0);
        stop();
    }

    bool ready() const { return left_ != nullptr; }

    void rearmPwm() {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        TCCR1A |= _BV(COM1A1) | _BV(WGM10);
        TCCR1B = (TCCR1B & 0xF8) | _BV(CS11) | _BV(WGM12);
        TCCR3A |= _BV(COM3C1) | _BV(WGM30);
        TCCR3B = (TCCR3B & 0xF8) | _BV(CS31) | _BV(WGM32);
        DDRB |= _BV(5);
        DDRE |= _BV(5);
#endif
    }

    void forceEnable() {
        ensureBegun();
        pinMode(MOTORENABLE, OUTPUT);
        digitalWrite(MOTORENABLE, LOW);
        rearmPwm();
    }

    void dumpDiag(const char* tag) {
        ensureBegun();
        forceEnable();
        Serial.print(F("[MOTORS] "));
        Serial.print(tag);
        Serial.print(F(" ready=1 OE="));
        Serial.print(digitalRead(MOTORENABLE) ? 1 : 0);
        Serial.print(F(" speed="));
        Serial.print(speed_);
        Serial.print(F(" cur="));
        Serial.print(curPwm_);
        Serial.print(F(" tgt="));
        Serial.print(targetPwm_);
        Serial.print(F(" run="));
        Serial.print(running_ ? 1 : 0);
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        Serial.print(F(" OCR1A="));
        Serial.print(OCR1A);
        Serial.print(F(" OCR3C="));
        Serial.print(OCR3C);
#endif
        Serial.println(F(" | need EXT_PWR 4xAA + PWR jumper OFF + common GND"));
    }

    void benchSpin(uint16_t msEach) {
        ensureBegun();
        uint8_t saved = speed_;
        setSpeed(255);
        forceEnable();
        dumpDiag("bench_pre");
        Serial.println(F("[MOTORS] BENCH FWD - watch M1/M2 wheels"));
        kickForward();
        dumpDiag("bench_fwd");
        delay(msEach);
        Serial.println(F("[MOTORS] BENCH BACK - watch M1/M2 wheels"));
        kickBackward();
        dumpDiag("bench_back");
        delay(msEach);
        stopImmediate_();
        setSpeed(saved);
        dumpDiag("bench_stop");
        Serial.println(F("[MOTORS] BENCH DONE - if no spin: EXT_PWR/AA dead or PWR jumper ON or M1/M2 unplugged"));
    }

    void setSpeed(uint8_t s) {
        speed_ = s;
        if (running_) targetPwm_ = s;
    }

    uint8_t speed() const { return speed_; }

    // Soft-ramp tick; call from nav.loop() ~every NAV_TICK_MS.
    void tickRamp() {
        if (!left_) return;
        if (curPwm_ == targetPwm_) return;
        uint32_t now = millis();
        uint16_t stepMs = (uint16_t)(MOTOR_RAMP_MS / max(1, (int)(255 / MOTOR_RAMP_STEP)));
        if (stepMs < 10) stepMs = 10;
        if ((uint32_t)(now - lastRampMs_) < stepMs) return;
        lastRampMs_ = now;
        if (curPwm_ < targetPwm_) {
            uint16_t n = (uint16_t)curPwm_ + MOTOR_RAMP_STEP;
            curPwm_ = (n >= targetPwm_) ? targetPwm_ : (uint8_t)n;
        } else {
            int n = (int)curPwm_ - MOTOR_RAMP_STEP;
            curPwm_ = (n <= (int)targetPwm_) ? targetPwm_ : (uint8_t)n;
        }
        applyPwm_();
        if (curPwm_ == 0 && targetPwm_ == 0) {
            left_->run(RELEASE);
            right_->run(RELEASE);
            running_ = false;
            dirL_ = RELEASE;
            dirR_ = RELEASE;
        }
    }

    void stop() {
        if (!left_) return;
        targetPwm_ = 0;
        // Fast stop for emergency/cliff: drop immediately.
        stopImmediate_();
    }

    // ONE drive path: all motion (AUTO/MANUAL/mtest) uses kick* full PWM.
    void forward() { kickForward(); }
    void backward() { kickBackward(); }
    void turnLeft() { kickTurnLeft(); }
    void turnRight() { kickTurnRight(); }

    bool running() const { return running_; }

    // Timed MANUAL / desk: jump to full target PWM (soft ramp from ~25 often
    // cannot break TT static friction before 800 ms burst ends / MQTT blocks).
    void kickForward() {
        ensureBegun();
        if (!left_) return;
        forceEnable();
        dirL_ = FORWARD; dirR_ = FORWARD;
        curPwm_ = speed_; targetPwm_ = speed_;
        left_->setSpeed(curPwm_);
        right_->setSpeed(curPwm_);
        left_->run(FORWARD);
        right_->run(FORWARD);
        running_ = true;
        rearmPwm();
        lastRampMs_ = millis();
    }
    void kickBackward() {
        ensureBegun();
        if (!left_) return;
        forceEnable();
        dirL_ = BACKWARD; dirR_ = BACKWARD;
        curPwm_ = speed_; targetPwm_ = speed_;
        left_->setSpeed(curPwm_);
        right_->setSpeed(curPwm_);
        left_->run(BACKWARD);
        right_->run(BACKWARD);
        running_ = true;
        rearmPwm();
        lastRampMs_ = millis();
    }
    void kickTurnLeft() {
        ensureBegun();
        if (!left_) return;
        forceEnable();
        dirL_ = BACKWARD; dirR_ = FORWARD;
        uint8_t ts = speed_;
        if (ts < MOTOR_SPEED_TURN) ts = MOTOR_SPEED_TURN;
        curPwm_ = ts; targetPwm_ = ts;
        left_->setSpeed(curPwm_);
        right_->setSpeed(curPwm_);
        left_->run(BACKWARD);
        right_->run(FORWARD);
        running_ = true;
        rearmPwm();
        lastRampMs_ = millis();
    }
    void kickTurnRight() {
        ensureBegun();
        if (!left_) return;
        forceEnable();
        dirL_ = FORWARD; dirR_ = BACKWARD;
        uint8_t ts = speed_;
        if (ts < MOTOR_SPEED_TURN) ts = MOTOR_SPEED_TURN;
        curPwm_ = ts; targetPwm_ = ts;
        left_->setSpeed(curPwm_);
        right_->setSpeed(curPwm_);
        left_->run(FORWARD);
        right_->run(BACKWARD);
        running_ = true;
        rearmPwm();
        lastRampMs_ = millis();
    }
    uint8_t curPwm() const { return curPwm_; }
    uint8_t targetPwm() const { return targetPwm_; }
    // MCU-side prove: OE active-low + OCR match kick target (does NOT prove EXT_PWR).
    bool pwmRegistersOk(uint8_t minPwm = 180) const {
        if (!running_ || curPwm_ < minPwm) return false;
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        if (OCR1A < minPwm || OCR3C < minPwm) return false;
#endif
        // MOTORENABLE /OE active LOW
        if (digitalRead(MOTORENABLE) != LOW) return false;
        return true;
    }
    uint8_t oePin() const { return digitalRead(MOTORENABLE) ? 1 : 0; }

private:
    void applyPwm_() {
        if (!left_) return;
        rearmPwm();
        left_->setSpeed(curPwm_);
        right_->setSpeed(curPwm_);
    }

    void stopImmediate_() {
        targetPwm_ = 0;
        curPwm_ = 0;
        if (left_) {
            left_->setSpeed(0);
            right_->setSpeed(0);
            left_->run(RELEASE);
            right_->run(RELEASE);
        }
        running_ = false;
        dirL_ = RELEASE;
        dirR_ = RELEASE;
    }

    AF_DCMotor* left_;
    AF_DCMotor* right_;
    uint8_t     speed_;
    uint8_t     curPwm_;
    uint8_t     targetPwm_;
    uint8_t     dirL_, dirR_;
    bool        running_;
    uint32_t    lastRampMs_;
};
