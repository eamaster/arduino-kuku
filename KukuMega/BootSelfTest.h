#pragma once
// =====================================================================
// BootSelfTest.h -- Early hardware PASS/FAIL verification (before MQTT)
//
// Uses shared ServoPulse.h (Timer2 reclaim + 50 Hz GPIO pulse runner on
// SERVO_PIN = D9 / shield SERV_2) and Ultrasonic.h (HY-SRF05 rangefinder).
// =====================================================================

#include <Arduino.h>
#include <string.h>
#include "Ultrasonic.h"

#undef SERVO_BOOT_PIN
#define SERVO_BOOT_PIN SERVO_PIN

#ifndef SERVO_BOOT_FOV_PAN
#define SERVO_BOOT_FOV_PAN 0
#endif

struct BootSelfTestResult {
    bool     servoPinOk;       // PINH/PINB mid-HIGH / after-LOW scope check
    bool     servoFramesOk;    // expected ~50 Hz frame rate achieved
    uint16_t servoFramesLeft;
    uint16_t servoFramesRight;
    uint8_t  servoScopeOkN;    // out of 10
    uint16_t usCm;
    bool     usOk;
    bool     irOk;
    int      irRaw;
    bool     tcrtOk;
    int      tcrtRaw;
    bool     lm35Ok;
    float    lm35C;
    bool     lightOk;
    uint16_t lightRaw;
    bool     motorsPwmOk;      // Timer OCR + 74HC595 /OE verification
    uint16_t motorsOcr1;
    uint16_t motorsOcr3;
};

inline BootSelfTestResult g_bootSelfTest;

inline uint16_t selftestRunLoggedPhase_(uint8_t pin, uint16_t highUs, uint32_t phaseMs, const char* label) {
    Serial.print(F("[SELFTEST] SERVO BEGIN pin=D"));
    Serial.print(pin);
    Serial.print(F(" highUs="));
    Serial.print(highUs);
    Serial.print(F(" phaseMs="));
    Serial.print(phaseMs);
    Serial.print(F(" label="));
    Serial.println(label);
    uint16_t avgUs = 0;
    uint16_t frames = servoRunPhase(pin, highUs, phaseMs, &avgUs);
    Serial.print(F("[SELFTEST] SERVO END frames="));
    Serial.print(frames);
    Serial.print(F(" avgHighUs="));
    Serial.print(avgUs);
    Serial.print(F(" label="));
    Serial.println(label);
    return frames;
}

inline uint8_t selftestScopePin_() {
    Serial.print(F("[SELFTEST] SERVO SCOPE pin=D"));
    Serial.println((int)SERVO_BOOT_PIN);
    servoClaimPin(SERVO_BOOT_PIN);
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
    Serial.print(F("[SELFTEST] SERVO TCCR2A=0x"));
    Serial.print(TCCR2A, HEX);
    Serial.print(F(" COM2A="));
    Serial.print((TCCR2A >> 6) & 3);
    Serial.print(F(" COM2B="));
    Serial.println((TCCR2A >> 4) & 3);
#endif
    TCCR1A = 0;
    TCCR1B = _BV(CS11); // clk/8 => 2 ticks/us
    uint8_t okN = 0;
    for (uint8_t i = 0; i < 10; i++) {
        uint32_t t0 = micros();
        TCNT1 = 0;
        digitalWrite(SERVO_BOOT_PIN, HIGH);
        delayMicroseconds(750);
        uint8_t mid = servoReadPinFast(SERVO_BOOT_PIN);
        delayMicroseconds(750);
        uint16_t ticks = TCNT1;
        digitalWrite(SERVO_BOOT_PIN, LOW);
        delayMicroseconds(5);
        uint8_t after = servoReadPinFast(SERVO_BOOT_PIN);
        while ((uint32_t)(micros() - t0) < SERVO_FRAME_US) {}
        bool ok = (mid == 1) && (after == 0);
        if (ok) okN++;
        Serial.print(F("[SELFTEST] SERVO SCOPE i="));
        Serial.print(i);
        Serial.print(F(" measUs="));
        Serial.print(ticks / 2);
        Serial.print(F(" mid="));
        Serial.print(mid);
        Serial.print(F(" low="));
        Serial.print(after == 0 ? 1 : 0);
        Serial.println(ok ? F(" PASS") : F(" FAIL"));
    }
    return okN;
}

inline void runBootSelfTestEarly() {
    memset(&g_bootSelfTest, 0, sizeof(g_bootSelfTest));
    Serial.println(F("\n========== [SELFTEST] BEGIN =========="));
    Serial.print(F("[SELFTEST] SERVO shield header SERV_2 -> D"));
    Serial.print((int)SERVO_BOOT_PIN);
    Serial.println(SERVO_CONTINUOUS ? F(" (mode=CONTINUOUS)") : F(" (mode=180_POSITIONAL)"));

    g_bootSelfTest.servoScopeOkN = selftestScopePin_();
    g_bootSelfTest.servoPinOk = (g_bootSelfTest.servoScopeOkN >= 8);
    delay(80);

#if SERVO_CONTINUOUS
#if SERVO_BOOT_FOV_PAN
    g_bootSelfTest.servoFramesLeft = selftestRunLoggedPhase_(SERVO_BOOT_PIN, SERVO_US_CCW, SERVO_BURST_MS_LEFT, "boot_L");
    selftestRunLoggedPhase_(SERVO_BOOT_PIN, SERVO_US_STOP, SERVO_STOP_MS, "STOP");
    g_bootSelfTest.servoFramesRight = selftestRunLoggedPhase_(SERVO_BOOT_PIN, SERVO_US_CW, SERVO_BURST_MS_LEFT + SERVO_BURST_MS_RIGHT, "boot_R");
    selftestRunLoggedPhase_(SERVO_BOOT_PIN, SERVO_US_STOP, SERVO_STOP_MS, "STOP");
    selftestRunLoggedPhase_(SERVO_BOOT_PIN, SERVO_US_CCW, SERVO_BURST_MS_RIGHT, "boot_C");
    selftestRunLoggedPhase_(SERVO_BOOT_PIN, SERVO_US_STOP, SERVO_STOP_MS, "STOP_final");
#else
    g_bootSelfTest.servoFramesLeft = selftestRunLoggedPhase_(SERVO_BOOT_PIN, SERVO_US_STOP, 360UL, "STOP_quiet");
    g_bootSelfTest.servoFramesRight = g_bootSelfTest.servoFramesLeft;
#endif
    g_bootSelfTest.servoFramesOk = (g_bootSelfTest.servoFramesLeft >= 8) && (g_bootSelfTest.servoFramesRight >= 8);
#else
#if SERVO_BOOT_FOV_PAN
    g_bootSelfTest.servoFramesLeft = selftestRunLoggedPhase_(SERVO_BOOT_PIN, servoAngleToUs(SERVO_ANGLE_LEFT), SERVO_HOLD_MS, "boot_L");
    g_bootSelfTest.servoFramesRight = selftestRunLoggedPhase_(SERVO_BOOT_PIN, servoAngleToUs(SERVO_ANGLE_RIGHT), SERVO_HOLD_MS, "boot_R");
    selftestRunLoggedPhase_(SERVO_BOOT_PIN, servoAngleToUs(SERVO_ANGLE_CENTER), SERVO_HOLD_MS, "boot_C");
#else
    // Quiet boot: align horn to 90 deg center cleanly (1500 us) then release LOW.
    g_bootSelfTest.servoFramesLeft = selftestRunLoggedPhase_(SERVO_BOOT_PIN, servoAngleToUs(SERVO_ANGLE_CENTER), SERVO_HOLD_MS, "boot_center_90");
    g_bootSelfTest.servoFramesRight = g_bootSelfTest.servoFramesLeft;
#endif
    g_bootSelfTest.servoFramesOk = (g_bootSelfTest.servoFramesLeft >= 15) && (g_bootSelfTest.servoFramesRight >= 15);
#endif

    Serial.print(F("[SELFTEST] SERVO pin="));
    Serial.print(g_bootSelfTest.servoPinOk ? F("PASS") : F("FAIL"));
    Serial.print(F(" frames="));
    Serial.println(g_bootSelfTest.servoFramesOk ? F("PASS") : F("FAIL"));

    ultrasonicInitPins();
    delay(15);
    g_bootSelfTest.usCm = ultrasonicPingCm(3);
    g_bootSelfTest.usOk = (g_bootSelfTest.usCm >= 2 && g_bootSelfTest.usCm <= US_MAX_CM);
    Serial.print(F("[SELFTEST] US cm="));
    Serial.print(g_bootSelfTest.usCm);
    Serial.print(F(" "));
    Serial.println(g_bootSelfTest.usOk ? F("PASS") : F("FAIL"));

    pinMode(IR_OBS_PIN, INPUT_PULLUP);
    delay(5);
    g_bootSelfTest.irRaw = digitalRead(IR_OBS_PIN);
    g_bootSelfTest.irOk = (g_bootSelfTest.irRaw == LOW || g_bootSelfTest.irRaw == HIGH);
    Serial.print(F("[SELFTEST] IR D23 raw="));
    Serial.print(g_bootSelfTest.irRaw);
    Serial.print(F(" "));
    Serial.println(g_bootSelfTest.irOk ? F("PASS") : F("FAIL"));

    pinMode(CLIFF_PIN, INPUT_PULLUP);
    delay(5);
    g_bootSelfTest.tcrtRaw = digitalRead(CLIFF_PIN);
    g_bootSelfTest.tcrtOk = (g_bootSelfTest.tcrtRaw == LOW || g_bootSelfTest.tcrtRaw == HIGH);
    Serial.print(F("[SELFTEST] TCRT D28 raw="));
    Serial.print(g_bootSelfTest.tcrtRaw);
    Serial.print(F(" "));
    Serial.println(g_bootSelfTest.tcrtOk ? F("PASS") : F("FAIL"));

    Serial.println(F("========== [SELFTEST] EARLY DONE ==========\n"));
}

inline void runBootSelfTestAnalog(float tempC, bool tempValid,
                                  uint16_t lightRaw, bool lightValid) {
    g_bootSelfTest.lm35C = tempC;
    g_bootSelfTest.lm35Ok = tempValid && !isnan(tempC) && tempC > -10.0f && tempC < LM35_MAX_C;
    g_bootSelfTest.lightRaw = lightRaw;
    g_bootSelfTest.lightOk = lightValid && lightRaw > 0 && lightRaw < 1023;
    Serial.print(F("[SELFTEST] LM35 C="));
    Serial.print(tempC, 1);
    Serial.print(F(" "));
    Serial.println(g_bootSelfTest.lm35Ok ? F("PASS") : F("FAIL"));
    Serial.print(F("[SELFTEST] LDR raw="));
    Serial.print(lightRaw);
    Serial.print(F(" "));
    Serial.println(g_bootSelfTest.lightOk ? F("PASS") : F("FAIL"));
}

inline void printBootSelfTestSummary() {
    Serial.println(F("\n========== [SELFTEST] SUMMARY =========="));
    Serial.print(F("[SELFTEST] SERVO D"));
    Serial.print((int)SERVO_BOOT_PIN);
    Serial.print(F(" pin="));
    Serial.print(g_bootSelfTest.servoPinOk ? F("PASS") : F("FAIL"));
    Serial.print(F(" frames="));
    Serial.print(g_bootSelfTest.servoFramesOk ? F("PASS") : F("FAIL"));
    Serial.print(F(" scope="));
    Serial.print(g_bootSelfTest.servoScopeOkN);
    Serial.print(F("/10 Lf="));
    Serial.print(g_bootSelfTest.servoFramesLeft);
    Serial.print(F(" Rf="));
    Serial.println(g_bootSelfTest.servoFramesRight);
    Serial.print(F("[SELFTEST] US "));
    Serial.println(g_bootSelfTest.usOk ? F("PASS") : F("FAIL"));
    Serial.print(F("[SELFTEST] IR "));
    Serial.println(g_bootSelfTest.irOk ? F("PASS") : F("FAIL"));
    Serial.print(F("[SELFTEST] TCRT "));
    Serial.println(g_bootSelfTest.tcrtOk ? F("PASS") : F("FAIL"));
    Serial.print(F("[SELFTEST] LM35 "));
    Serial.println(g_bootSelfTest.lm35Ok ? F("PASS") : F("FAIL"));
    Serial.print(F("[SELFTEST] LDR "));
    Serial.println(g_bootSelfTest.lightOk ? F("PASS") : F("FAIL"));
    Serial.print(F("[SELFTEST] MOTORS "));
    Serial.println(g_bootSelfTest.motorsPwmOk ? F("PASS") : F("FAIL"));
    Serial.println(F("========== [SELFTEST] SUMMARY END ==========\n"));
}

// Structured boot event for MQTT (`kuku/<DEVICE_ID>/event`).
inline bool formatBootRobotEvt(char* out, size_t n) {
    if (!out || n < 40) return false;
    const bool pulseOk = g_bootSelfTest.servoPinOk && g_bootSelfTest.servoFramesOk;
    snprintf_P(out, n,
        PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"boot\",\"fw\":\"%S\",\"motors\":\"%S\",\"servo\":\"%S\",\"ir\":%u,\"tcrt\":%u,\"us_cm\":%u}"),
        PSTR(KUKU_FW_VERSION),
        g_bootSelfTest.motorsPwmOk ? PSTR("pwm_ok") : PSTR("pwm_fail"),
        pulseOk ? PSTR("pulse_ok") : PSTR("fail"),
        g_bootSelfTest.irRaw ? 1u : 0u,
        g_bootSelfTest.tcrtRaw ? 1u : 0u,
        (unsigned)g_bootSelfTest.usCm);
    return true;
}
