// =====================================================================
// IR.h -- HW-201 IR ground/cliff module (faces DOWN; digital OUT -> IR_OBS_PIN / D23).
// Replaces the old VS1838B+LED Timer1 proximity sensor (D11/D2), which
// conflicted with the L293D motor shield.
// Keeps the IrProx API surface used by KukuMega.ino / MQTT "ir" commands.
//
// Polarity (IR_OBS_ACTIVE_LOW=1):
//   LOW  = reflection = ground present under chassis
//   HIGH = no reflection = cliff / edge (or sensor unplugged with pull-up)
// This is NOT a front obstacle bumper. Ultrasonic handles forward obstacles;
// this module assists cliff/ground for RobotNav (priority reverse+turn).
// =====================================================================
#pragma once
#include <Arduino.h>
#include "config.h"

class IrProx {
public:
    void begin() {
        pinMode(IR_OBS_PIN, INPUT_PULLUP);
        reset();
    }
    void reset() {
        bool ground = readGroundPresent();
        near_ = ground;
        hist_ = ground ? 0xFF : 0x00;
        clr_ = 0; nearCount_ = 0; sweeps_ = 0;
        str_ = ground ? 8 : 0;
    }
    void setEnabled(bool on) {
        if (on != en_) { en_ = on; reset(); }
    }
    bool enabled() const { return en_; }
    void setSens(uint8_t s) { sens_ = s < 1 ? 1 : (s > 6 ? 6 : s); }
    uint8_t sens() const { return sens_; }

    // Camera/scope test stubs (HW-201 has no TX LED we drive).
    void startTest(uint8_t mode, uint16_t secs) {
        (void)mode;
        if (secs < 1) secs = 1;
        if (secs > 120) secs = 120;
        test_ = 1;
        testUntil_ = millis() + secs * 1000UL;
    }
    void stopTest() { test_ = 0; }
    uint8_t testing() const { return test_; }

    // returns 1 = became ground (reflection), 2 = became cliff (lost ground), 0 = nothing
    uint8_t loop(bool paused) {
        uint32_t now = millis();
        if (test_) {
            if ((int32_t)(now - testUntil_) >= 0) stopTest();
            return 0;
        }
        if (!en_ || paused || now - lastTick_ < 25UL) return 0;
        lastTick_ = now;
        if (sweeps_ < 60000) sweeps_++;

        bool ground = readGroundPresent();
        str_ = ground ? 8 : 0;
        hist_ = (hist_ << 1) | (ground ? 1 : 0);

        if (!near_) {
            // 2 of last 3 samples -> ground present (both LEDs lit)
            if (__builtin_popcount(hist_ & 0x07) >= 2) {
                near_ = true; clr_ = 0; nearCount_++; return 1;
            }
        } else {
            // Fast 2-sample debounce when losing ground (one LED off = hole/space at bottom)
            clr_ = ground ? 0 : clr_ + 1;
            if (clr_ >= 2) { near_ = false; hist_ = 0; return 2; }
        }
        return 0;
    }

    // Legacy name "near" == ground reflection present (both LEDs lit).
    bool near() const { return near_; }
    bool groundPresent() const { return near_; }
    // Cliff/hole active if debounced lost or raw pin reads open air (one LED off).
    bool isCliff() const { return en_ && (!near_ || rawCliff()); }
    // Instant (undebounced) cliff read: true when one LED is off (hole/space).
    bool rawCliff() const {
        if (!en_) return false;
        return !readGroundPresent();
    }
    uint8_t strength() const { return str_; }
    uint8_t baseline() const { return 0; }
    bool saturated() const { return false; }
    uint16_t ambientSweeps() const { return 0; }
    uint8_t ambientPct() const { return 0; }
    uint8_t rawBits() const { return near_ ? 0xFF : 0; }
    bool rxIdleLow() const { return readGroundPresent(); }
    uint16_t nearCount() const { return nearCount_; }
    bool stuck() const { return false; }

private:
    static bool readGroundPresent() {
        int v = digitalRead(IR_OBS_PIN);
#if IR_OBS_ACTIVE_LOW
        return v == LOW;   // LOW = reflection = ground
#else
        return v == HIGH;
#endif
    }

    bool en_ = true;
    uint8_t sens_ = 2;
    uint32_t lastTick_ = 0;
    uint8_t hist_ = 0, clr_ = 0, str_ = 0, test_ = 0;
    bool near_ = false;
    uint32_t testUntil_ = 0;
    uint16_t sweeps_ = 0, nearCount_ = 0;
};
