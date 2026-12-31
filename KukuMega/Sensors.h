// =====================================================================
// Sensors.h  -  Kuku Mega: LM35 temperature (A0, INTERNAL1V1) and
//               photocell / LDR divider (A1, DEFAULT 5V reference).
// Calibration & noise rejection:
//   - Full REF_SETTLE_MS (50 ms) wait after DEFAULT->INTERNAL1V1 so the
//     100 nF AREF cap bleeds from 5.0 V down to 1.100 V before sampling.
//   - Discharge ADC sample-and-hold cap via internal GND mux (0x1F) before
//     reading A0 so A1 (~3 V) cannot inject positive charge onto LM35.
//   - 16-sample trimmed mean (drop lowest 4 & highest 4) rejects Wi-Fi TX
//     ground-bounce spikes + gentle IIR smoothing.
//   - EEPROM-persisted calDeciC offset (0.1 C steps, -25.0..+25.0 C) for
//     ATmega1280 bandgap spread (1.0-1.2 V) and ground IR offset.
// =====================================================================
#pragma once
#include <Arduino.h>
#include <math.h>
#include "config.h"

void kukuServoIdle();

class TempSensor {
public:
    TempSensor() : rawTempC_(NAN), calDeciC_(TEMP_CAL_DECI_DEFAULT),
                   lastRawAdc_(0), valid_(false), lastTempMs_(0),
                   lightRaw_(0), lightValid_(false), lastLightMs_(0),
                   refSwitchMs_(0), refSwitchPending_(true) {}

    void begin() {
        analogReference(INTERNAL1V1);
        discard(LM35_PIN, 4);   // commits ADMUX = INTERNAL1V1 (lazy wiring_analog.c)
        refSwitchMs_ = millis();
        refSwitchPending_ = true;
        sample(true);           // waits full REF_SETTLE_MS (50 ms), cold sample
#if LIGHT_ENABLED
        sampleLight();
#endif
    }

    // Returns bit0 = new temperature reading, bit1 = new light reading.
    uint8_t loop() {
        uint8_t r = 0;
        uint32_t now = millis();
        const bool tempDue = (uint32_t)(now - lastTempMs_) >= SENSOR_SAMPLE_MS;
        const bool refSettled = !refSwitchPending_ || (uint32_t)(now - refSwitchMs_) >= REF_SETTLE_MS;
        // Prioritize settled LM35 sample so 1 s LDR switching never starves it.
        if (tempDue && refSettled) {
            sample();
            r |= 1;
        }
#if LIGHT_ENABLED
        if (!tempDue && (uint32_t)(now - lastLightMs_) >= LIGHT_SAMPLE_MS) {
            sampleLight();
            r |= 2;
        }
#endif
        return r;
    }

    // LM35 (INTERNAL1V1) with full AREF settle, S&H GND discharge, trimmed mean.
    void sample(bool resetFilter = false) {
        while (refSwitchPending_ && (uint32_t)(millis() - refSwitchMs_) < REF_SETTLE_MS) {
            kukuServoIdle();
            analogRead(LM35_PIN);
        }
        refSwitchPending_ = false;
        dischargeSampleHold_();
        discard(LM35_PIN, 6);

        uint16_t raw[16];
        for (uint8_t i = 0; i < 16; i++) {
            raw[i] = (uint16_t)analogRead(LM35_PIN);
            delayMicroseconds(300);
            if ((i & 3) == 3) kukuServoIdle();
        }
        // Insertion sort 16 readings; average middle 8 to reject Wi-Fi TX spikes.
        for (uint8_t i = 1; i < 16; i++) {
            uint16_t key = raw[i];
            int8_t j = (int8_t)i - 1;
            while (j >= 0 && raw[j] > key) {
                raw[j + 1] = raw[j];
                j--;
            }
            raw[j + 1] = key;
        }
        uint32_t midSum = 0;
        for (uint8_t i = 4; i < 12; i++) midSum += raw[i];
        lastRawAdc_ = (uint16_t)((midSum + 4) / 8);
        float measuredC = (midSum / 8.0f) * (LM35_VREF_MV / 10.0f) / LM35_ADC_STEPS;

        if (!valid_ || resetFilter || fabsf(measuredC - rawTempC_) > 4.0f) {
            rawTempC_ = measuredC;
        } else {
            rawTempC_ = rawTempC_ * 0.70f + measuredC * 0.30f;
        }
        valid_ = true;
        lastTempMs_ = millis();
    }

    // Photocell (DEFAULT 5V), then restore INTERNAL1V1 for the LM35.
    void sampleLight() {
        lastLightMs_ = millis();
        analogReference(DEFAULT);
        discard(LIGHT_PIN, 10);
        uint16_t sum = 0;
        for (uint8_t i = 0; i < 8; i++) sum += analogRead(LIGHT_PIN);
        lightRaw_ = sum / 8;
        lightValid_ = true;
        analogReference(INTERNAL1V1);
        dischargeSampleHold_();
        discard(LM35_PIN, 3);
        refSwitchMs_ = millis();
        refSwitchPending_ = true;
    }

    void setCalDeciC(int16_t d) {
        if (d < TEMP_CAL_DECI_MIN) d = TEMP_CAL_DECI_MIN;
        if (d > TEMP_CAL_DECI_MAX) d = TEMP_CAL_DECI_MAX;
        calDeciC_ = d;
    }
    int16_t  calDeciC()    const { return calDeciC_; }
    float    calOffsetC()  const { return calDeciC_ * 0.1f; }
    float    rawTempC()    const { return rawTempC_; }
    float    tempC()       const { return valid_ ? (rawTempC_ + calOffsetC()) : NAN; }
    uint16_t lastRawAdc()  const { return lastRawAdc_; }
    bool     isValid()     const { return valid_; }
    uint16_t lightRaw()    const { return lightRaw_; }
    uint8_t  lightPct()    const { return (uint8_t)((uint32_t)lightRaw_ * 100UL / 1023UL); }
    bool     lightValid()  const { return lightValid_; }

    // Calibrate offset so current settled raw reading equals actualDeciC (0.1 C units).
    int16_t calibrateToActualDeciC(int16_t actualDeciC) {
        sample(true);
        int16_t rawDeci = (int16_t)(rawTempC_ >= 0.0f ? (rawTempC_ * 10.0f + 0.5f) : (rawTempC_ * 10.0f - 0.5f));
        setCalDeciC(actualDeciC - rawDeci);
        return calDeciC_;
    }

    // Writes e.g. "24.3" into buf (len >= 8).
    void format(char* buf, uint8_t len) const {
        if (!valid_) { strncpy(buf, "null", len); return; }
        dtostrf(tempC(), 1, 1, buf);
    }
    void formatRaw(char* buf, uint8_t len) const {
        if (!valid_) { strncpy(buf, "null", len); return; }
        dtostrf(rawTempC_, 1, 1, buf);
    }
    void formatCal(char* buf, uint8_t len) const {
        dtostrf(calOffsetC(), 1, 1, buf);
    }

private:
    float    rawTempC_;
    int16_t  calDeciC_;
    uint16_t lastRawAdc_;
    bool     valid_;
    uint32_t lastTempMs_;
    uint16_t lightRaw_;
    bool     lightValid_;
    uint32_t lastLightMs_;
    uint32_t refSwitchMs_;
    bool     refSwitchPending_;

    static void discard(uint8_t pin, uint8_t n) {
        for (uint8_t i = 0; i < n; i++) analogRead(pin);
    }

    // Discharge internal ADC S&H capacitor using GND channel (0x1F) under INTERNAL1V1.
    static void dischargeSampleHold_() {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        ADCSRB &= (uint8_t)~_BV(MUX5);
        ADMUX = (uint8_t)((INTERNAL1V1 << 6) | 0x1F);
        for (uint8_t i = 0; i < 2; i++) {
            ADCSRA |= _BV(ADSC);
            while (ADCSRA & _BV(ADSC)) {}
        }
#endif
    }
};
