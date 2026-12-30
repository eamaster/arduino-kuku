// =====================================================================
// Sensors.h  -  Kuku Mega: LM35 temperature (A0, INTERNAL1V1) and
//               photocell / LDR divider (A1, DEFAULT 5V reference).
// tempC    = raw * 110.0 / 1023   (10 mV/C with 1.1 V reference)
// lightPct = raw * 100 / 1023     (5V -> LDR -> A1, 10k A1 -> GND)
// Non-blocking: short sample bursts (~3 ms) from loop(), no delay().
// Reference switching: after DEFAULT->INTERNAL1V1 the AREF node needs time
// to settle, so LM35 is only sampled >= REF_SETTLE_MS after switching back.
// =====================================================================
#pragma once
#include <Arduino.h>
#include "config.h"

void kukuServoIdle();

class TempSensor {
public:
    TempSensor() : tempC_(NAN), valid_(false), lastTempMs_(0),
                   lightRaw_(0), lightValid_(false), lastLightMs_(0),
                   refSwitchMs_(0) {}

    void begin() {
        analogReference(INTERNAL1V1);
        discard(LM35_PIN, 10);
        sample();
#if LIGHT_ENABLED
        sampleLight();
#endif
    }

    // Returns bit0 = new temperature reading, bit1 = new light reading.
    uint8_t loop() {
        uint8_t r = 0;
        uint32_t now = millis();
#if LIGHT_ENABLED
        if (now - lastLightMs_ >= LIGHT_SAMPLE_MS) { sampleLight(); r |= 2; }
#endif
        if (now - lastTempMs_ >= SENSOR_SAMPLE_MS &&
            now - refSwitchMs_ >= REF_SETTLE_MS) { sample(); r |= 1; }
        return r;
    }

    // LM35 (INTERNAL1V1). Extra discards if the reference was switched recently.
    void sample() {
        lastTempMs_ = millis();
        // INTERNAL1V1 needs ~5 ms to settle after DEFAULT (measured with
        // LDR_Diag). If forced early (cmd temp), keep discarding until 10 ms.
        while (millis() - refSwitchMs_ < 10) { kukuServoIdle(); analogRead(LM35_PIN); }
        discard(LM35_PIN, 4);
        uint32_t sum = 0;
        for (uint8_t i = 0; i < 16; i++) sum += analogRead(LM35_PIN);
        tempC_ = (sum / 16.0f) * 110.0f / 1023.0f;
        valid_ = true;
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
        discard(LM35_PIN, 3);
        refSwitchMs_ = millis();
    }

    float    tempC()      const { return tempC_; }
    bool     isValid()    const { return valid_; }
    uint16_t lightRaw()   const { return lightRaw_; }
    uint8_t  lightPct()   const { return (uint8_t)((uint32_t)lightRaw_ * 100UL / 1023UL); }
    bool     lightValid() const { return lightValid_; }

    // Writes e.g. "31.7" into buf (len >= 8).
    void format(char* buf, uint8_t len) const {
        if (!valid_) { strncpy(buf, "null", len); return; }
        dtostrf(tempC_, 1, 1, buf);
    }

private:
    float    tempC_;
    bool     valid_;
    uint32_t lastTempMs_;
    uint16_t lightRaw_;
    bool     lightValid_;
    uint32_t lastLightMs_;
    uint32_t refSwitchMs_;

    static void discard(uint8_t pin, uint8_t n) { for (uint8_t i = 0; i < n; i++) analogRead(pin); }
};
