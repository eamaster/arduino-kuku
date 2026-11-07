// =====================================================================
// Buzzer.h  -  Kuku Mega: passive buzzer on BUZZER_PIN via tone().
// Non-blocking millis()-based note sequencer for short chimes.
// Mega D9 == OC2B (shield SERV_2) and D10 == OC2A (shield SER1) on Timer2.
// tone() owns Timer2; ALWAYS reclaim COM2A/COM2B after every tone/noTone
// so bit-bang servo pulses on SERVO_PIN remain pure GPIO.
// =====================================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "ServoPulse.h"
#include "DisplayRenderer.h"   // Emotion enum

struct Note { uint16_t freq; uint16_t ms; };   // freq 0 = rest, ms 0 = end

static const Note CHIME_HAPPY[]     PROGMEM = { {1319,90}, {0,30}, {1760,140}, {0,0} };
static const Note CHIME_SAD[]       PROGMEM = { {880,160}, {0,30}, {659,220}, {0,0} };
static const Note CHIME_ANGRY[]     PROGMEM = { {220,250}, {0,0} };
static const Note CHIME_SURPRISED[] PROGMEM = { {2637,60}, {0,0} };
static const Note CHIME_THINKING[]  PROGMEM = { {988,70}, {0,60}, {988,70}, {0,0} };

class Buzzer {
public:
    static void reclaimServoPin() { servoReclaimTimer2(); }

    Buzzer() : seq_(nullptr), idx_(0), noteEndMs_(0), playing_(false) {}

    void begin() {
        pinMode(BUZZER_PIN, OUTPUT);
        digitalWrite(BUZZER_PIN, LOW);
        reclaimServoPin();
    }

    // Single beep (clamped). tone() with duration is non-blocking.
    void beep(uint16_t freq, uint16_t ms) {
#if BUZZER_ENABLED
        stop();
        if (freq < 50) freq = 50;
        if (freq > 10000) freq = 10000;
        if (ms < 10) ms = 10;
        if (ms > 400) ms = 400;   // never long tones (cliff spam / Timer2 hold)
        tone(BUZZER_PIN, freq, ms);
        reclaimServoPin();
#else
        (void)freq; (void)ms;
#endif
    }

    // Short chime for a face change. NEUTRAL / SLEEPING / OFFLINE: silent.
    void chimeFor(Emotion e) {
#if BUZZER_ENABLED && CHIME_ON_FACE
        const Note* s = nullptr;
        switch (e) {
            case Emotion::HAPPY:     s = CHIME_HAPPY;     break;
            case Emotion::SAD:       s = CHIME_SAD;       break;
            case Emotion::ANGRY:     s = CHIME_ANGRY;     break;
            case Emotion::SURPRISED: s = CHIME_SURPRISED; break;
            case Emotion::THINKING:  s = CHIME_THINKING;  break;
            default: break;
        }
        if (s) play(s);
#else
        (void)e;
#endif
    }

    void loop() {
        // Always reclaim Timer2 COM2A/COM2B even when idle -- tone duration ISR may finish later.
        reclaimServoPin();
        if (!playing_) return;
        if ((int32_t)(millis() - noteEndMs_) < 0) return;
        startNote();
    }

private:
    const Note* seq_;
    uint8_t     idx_;
    uint32_t    noteEndMs_;
    bool        playing_;

    void play(const Note* s) { stop(); seq_ = s; idx_ = 0; playing_ = true; startNote(); }

    void stop() {
        playing_ = false;
        noTone(BUZZER_PIN);
        digitalWrite(BUZZER_PIN, LOW);
        reclaimServoPin();
    }

    void startNote() {
        uint16_t f  = pgm_read_word(&seq_[idx_].freq);
        uint16_t ms = pgm_read_word(&seq_[idx_].ms);
        if (ms == 0) { stop(); return; }
        if (f) {
            if (ms > 400) ms = 400;
            tone(BUZZER_PIN, f, ms);
        } else {
            noTone(BUZZER_PIN);
        }
        reclaimServoPin();
        noteEndMs_ = millis() + ms;
        idx_++;
    }
};
