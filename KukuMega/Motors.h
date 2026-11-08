// =====================================================================
// Motors.h -- L293D Motor Shield v1 (AFMotor) differential chassis driver
//
// Configurable channels via config.h (default: M1 left / D11, M2 right / D3)
// with per-side polarity (MOTOR_LEFT_POLARITY / MOTOR_RIGHT_POLARITY).
//
// Why custom ~1 kHz Fast PWM re-arm on ATmega1280/2560?
//   1. AFMotor on Mega hardcodes clk/8 (7.81 kHz) for Timer1/Timer3, which
//      increases switching loss across L293D Darlington drops and stalls TT
//      gearmotors at partial duty. clk/64 (976 Hz) gives crisp starting torque.
//   2. BootSelfTest uses Timer1 in setup(); clean assignment (=, not |=)
//      restores 8-bit Fast PWM deterministically.
//   3. Never call digitalRead() on PWM/timer pins (D3, D5, D6, D7, D11) --
//      wiring_digital.c invokes turnOffPWM(timer), disconnecting PWM!
// =====================================================================
#pragma once

#include <Arduino.h>
#include <AFMotor.h>
#include "config.h"

#ifndef MOTOR_LEFT_CH
#define MOTOR_LEFT_CH 1
#endif
#ifndef MOTOR_RIGHT_CH
#define MOTOR_RIGHT_CH 2
#endif
#ifndef MOTOR_LEFT_POLARITY
#define MOTOR_LEFT_POLARITY 1
#endif
#ifndef MOTOR_RIGHT_POLARITY
#define MOTOR_RIGHT_POLARITY 1
#endif
#ifndef MOTOR_RAMP_MS
#define MOTOR_RAMP_MS 150
#endif
#ifndef MOTOR_RAMP_STEP
#define MOTOR_RAMP_STEP 25
#endif
#ifndef MOTOR_MIN_PROVE_PWM
#define MOTOR_MIN_PROVE_PWM 180
#endif

class ChassisMotors {
public:
    ChassisMotors() : left_(nullptr), right_(nullptr),
                      speed_(MOTOR_SPEED_DEFAULT), curPwm_(0), targetPwm_(0),
                      dirL_(RELEASE), dirR_(RELEASE),
                      running_(false), lastRampMs_(0) {}

    void begin() { /* deferred until after early boot self-test */ }

    void ensureBegun() {
        if (left_) return;
        static AF_DCMotor leftM(MOTOR_LEFT_CH, MOTOR12_1KHZ);
        static AF_DCMotor rightM(MOTOR_RIGHT_CH, MOTOR12_1KHZ);
        left_ = &leftM;
        right_ = &rightM;
        rearmPwm();
        left_->setSpeed(0);
        right_->setSpeed(0);
        stop();
    }

    bool ready() const { return left_ != nullptr; }

    void rearmPwm() {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        const bool sameTimer3 =
            ((MOTOR_LEFT_CH == 2 && MOTOR_RIGHT_CH == 4) ||
             (MOTOR_LEFT_CH == 4 && MOTOR_RIGHT_CH == 2));
        if (sameTimer3) {
            DDRE |= _BV(5) | _BV(3);
            TCCR3A = _BV(COM3C1) | _BV(COM3A1) | _BV(WGM30);
#if MOTOR_PWM_PRESCALER_256
            TCCR3B = _BV(WGM32) | _BV(CS32);
#else
            TCCR3B = _BV(WGM32) | _BV(CS31) | _BV(CS30);
#endif
        } else {
            rearmChannelPwm_(MOTOR_LEFT_CH);
            rearmChannelPwm_(MOTOR_RIGHT_CH);
        }
#endif
    }

    void forceEnable() {
        ensureBegun();
        pinMode(MOTORENABLE, OUTPUT);
        digitalWrite(MOTORENABLE, LOW);
        rearmPwm();
    }

    // Read 74HC595 /OE (Mega D7 = PH4) directly without digitalRead() turnOffPWM().
    uint8_t oePin() const {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        return (PINH & _BV(4)) ? 1 : 0;
#else
        return digitalRead(MOTORENABLE) ? 1 : 0;
#endif
    }

    uint16_t leftOcr() const  { return channelOcr_(MOTOR_LEFT_CH); }
    uint16_t rightOcr() const { return channelOcr_(MOTOR_RIGHT_CH); }

    void dumpDiag(const char* tag) {
        ensureBegun();
        forceEnable();
        Serial.print(F("[MOTORS] "));
        Serial.print(tag);
        Serial.print(F(" M")); Serial.print((int)MOTOR_LEFT_CH);
        Serial.print(F("/M")); Serial.print((int)MOTOR_RIGHT_CH);
        Serial.print(F(" OE=")); Serial.print(oePin());
        Serial.print(F(" speed=")); Serial.print(speed_);
        Serial.print(F(" cur=")); Serial.print(curPwm_);
        Serial.print(F(" tgt=")); Serial.print(targetPwm_);
        Serial.print(F(" run=")); Serial.print(running_ ? 1 : 0);
        Serial.print(F(" ocrL=")); Serial.print(leftOcr());
        Serial.print(F(" ocrR=")); Serial.println(rightOcr());
    }

    void benchSpin(uint16_t msEach) {
        ensureBegun();
        uint8_t saved = speed_;
        setSpeed(255);
        forceEnable();
        dumpDiag("bench_pre");
        kickForward();
        dumpDiag("bench_fwd");
        delay(msEach);
        kickBackward();
        dumpDiag("bench_back");
        delay(msEach);
        stopImmediate_();
        setSpeed(saved);
        dumpDiag("bench_stop");
    }

    void setSpeed(uint8_t s) {
        speed_ = s;
        if (running_) {
            targetPwm_ = s;
            curPwm_ = s;
            applyPwm_();
        }
    }

    uint8_t speed() const { return speed_; }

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
        stopImmediate_();
    }

    void forward()       { kickForward(); }
    void backward()      { kickBackward(); }
    void turnLeft()      { kickTurnLeft(); }
    void turnRight()     { kickTurnRight(); }

    void kickForward()   { drive_(+1, +1, 0); }
    void kickBackward()  { drive_(-1, -1, 0); }
    void kickTurnLeft()  { drive_(-1, +1, MOTOR_SPEED_TURN); }
    void kickTurnRight() { drive_(+1, -1, MOTOR_SPEED_TURN); }

    bool running() const { return running_; }
    uint8_t curPwm() const { return curPwm_; }
    uint8_t targetPwm() const { return targetPwm_; }

    bool pwmRegistersOk(uint8_t minPwm = MOTOR_MIN_PROVE_PWM) const {
        if (!running_ || curPwm_ < minPwm) return false;
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        if (leftOcr() < minPwm || rightOcr() < minPwm) return false;
#endif
        return oePin() == 0;
    }

private:
    static uint8_t signToDir_(int8_t sign) {
        if (sign > 0) return FORWARD;
        if (sign < 0) return BACKWARD;
        return RELEASE;
    }

#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
    static void rearmChannelPwm_(uint8_t ch) {
        switch (ch) {
        case 1: // M1 = D11 (PB5 / OC1A)
            DDRB  |= _BV(5);
            TCCR1A = _BV(COM1A1) | _BV(WGM10);
#if MOTOR_PWM_PRESCALER_256
            TCCR1B = _BV(WGM12) | _BV(CS12); // clk/256 = 244 Hz (high inductive torque)
#else
            TCCR1B = _BV(WGM12) | _BV(CS11) | _BV(CS10); // clk/64 = 976 Hz
#endif
            break;
        case 2: // M2 = D3 (PE5 / OC3C)
            DDRE  |= _BV(5);
            TCCR3A = _BV(COM3C1) | _BV(WGM30);
#if MOTOR_PWM_PRESCALER_256
            TCCR3B = _BV(WGM32) | _BV(CS32); // clk/256 = 244 Hz (high inductive torque)
#else
            TCCR3B = _BV(WGM32) | _BV(CS31) | _BV(CS30); // clk/64 = 976 Hz
#endif
            break;
        case 3: // M3 = D6 (PH3 / OC4A)
            DDRH  |= _BV(3);
            TCCR4A = _BV(COM4A1) | _BV(WGM40);
#if MOTOR_PWM_PRESCALER_256
            TCCR4B = _BV(WGM42) | _BV(CS42);
#else
            TCCR4B = _BV(WGM42) | _BV(CS41) | _BV(CS40);
#endif
            break;
        case 4: // M4 = D5 (PE3 / OC3A)
            DDRE  |= _BV(3);
            TCCR3A = _BV(COM3A1) | _BV(WGM30);
#if MOTOR_PWM_PRESCALER_256
            TCCR3B = _BV(WGM32) | _BV(CS32);
#else
            TCCR3B = _BV(WGM32) | _BV(CS31) | _BV(CS30);
#endif
            break;
        default:
            break;
        }
    }
#endif

    static uint16_t channelOcr_(uint8_t ch) {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        switch (ch) {
        case 1: return OCR1A;
        case 2: return OCR3C;
        case 3: return OCR4A;
        case 4: return OCR3A;
        default: return 0;
        }
#else
        (void)ch;
        return 255;
#endif
    }

    void drive_(int8_t leftSign, int8_t rightSign, uint8_t minPwmFloor) {
        ensureBegun();
        if (!left_) return;
        forceEnable();
        uint8_t newDirL = signToDir_((int8_t)(leftSign * (MOTOR_LEFT_POLARITY >= 0 ? 1 : -1)));
        uint8_t newDirR = signToDir_((int8_t)(rightSign * (MOTOR_RIGHT_POLARITY >= 0 ? 1 : -1)));
        // Brief coast dead-time when reversing an active wheel to prevent H-bridge current spikes.
        if (running_ && ((dirL_ != RELEASE && dirL_ != newDirL) ||
                         (dirR_ != RELEASE && dirR_ != newDirR))) {
            left_->setSpeed(0);
            right_->setSpeed(0);
            left_->run(RELEASE);
            right_->run(RELEASE);
            delay(15);
        }
        dirL_ = newDirL;
        dirR_ = newDirR;
        uint8_t pwm = speed_;
        if (pwm < minPwmFloor) pwm = minPwmFloor;
        curPwm_ = pwm;
        targetPwm_ = pwm;
        left_->run(dirL_);
        right_->run(dirR_);
        rearmPwm();
        left_->setSpeed(curPwm_);
        right_->setSpeed(curPwm_);
        running_ = true;
        lastRampMs_ = millis();
    }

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
    uint8_t     dirL_;
    uint8_t     dirR_;
    bool        running_;
    uint32_t    lastRampMs_;
};
