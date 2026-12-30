// =====================================================================
// Ultrasonic.h  --  Shared HY-SRF05 / HC-SR04 rangefinder helper
// Single source of truth used by both BootSelfTest.h and RobotNav.h.
// =====================================================================
#pragma once

#include <Arduino.h>
#include "config.h"

void kukuServoIdle();

inline void ultrasonicInitPins(uint8_t trigPin = US_TRIG_PIN, uint8_t echoPin = US_ECHO_PIN) {
    pinMode(trigPin, OUTPUT);
    digitalWrite(trigPin, LOW);
    pinMode(echoPin, INPUT);
}

inline uint16_t ultrasonicPingOnceCm(uint8_t trigPin = US_TRIG_PIN,
                                     uint8_t echoPin = US_ECHO_PIN,
                                     uint16_t maxCm = US_MAX_CM) {
    kukuServoIdle();
    digitalWrite(trigPin, LOW);
    delayMicroseconds(2);
    digitalWrite(trigPin, HIGH);
    delayMicroseconds(10);
    digitalWrite(trigPin, LOW);
    unsigned long us = pulseIn(echoPin, HIGH, 14000UL);
    kukuServoIdle();
    if (us == 0) return 0;
    uint16_t cm = (uint16_t)(us / 58UL);
    if (cm == 0) cm = 1;
    if (cm > maxCm) cm = maxCm;
    return cm;
}

// Ping with lightweight retry only when an echo times out (0), avoiding false
// zero readings on oblique surfaces without slowing normal loop() ticks.
inline uint16_t ultrasonicPingCm(uint8_t retries = 2) {
    for (uint8_t attempt = 0; attempt <= retries; attempt++) {
        uint16_t cm = ultrasonicPingOnceCm();
        if (cm > 0) return cm;
        if (attempt < retries) {
            uint32_t wt = millis();
            while (millis() - wt < 8UL) kukuServoIdle();
        }
    }
    return 0;
}

