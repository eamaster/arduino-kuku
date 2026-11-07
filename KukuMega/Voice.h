// =====================================================================
// Voice.h -- DFPlayer Mini on Serial3 (TX3=D14 -> DF RX via 1k, RX3=D15 <- DF TX)
// Prefer spoken phrases over the (disabled) buzzer.
// Library: DFRobotDFPlayerMini
//
// SD card layout (FAT16/32, folder 01):
//   01/001.mp3  boot / hello      (VOICE_TRACK_BOOT)
//   01/002.mp3  obstacle ahead    (VOICE_TRACK_OBSTACLE)
//   01/003.mp3  edge / cliff      (VOICE_TRACK_EDGE)
//   01/004.mp3  happy / clear     (VOICE_TRACK_HAPPY)
// =====================================================================
#pragma once
#include <Arduino.h>
#include "config.h"

#if VOICE_ENABLED
#include <DFRobotDFPlayerMini.h>
#endif

class VoicePlayer {
public:
    VoicePlayer() : ok_(false), lastTrack_(0), lastMs_(0) {}

    bool begin() {
#if VOICE_ENABLED
        Serial3.begin(DF_BAUD);
        delay(300);
        ok_ = df_.begin(Serial3, /*isACK=*/true, /*doReset=*/true);
        if (ok_) {
            df_.volume(VOICE_VOLUME);
            df_.EQ(DFPLAYER_EQ_NORMAL);
        }
#if DEBUG_ENABLED
        Serial.print(F("[VOICE] DFPlayer: "));
        Serial.println(ok_ ? F("OK") : F("NOT FOUND"));
#endif
        return ok_;
#else
        return false;
#endif
    }

    bool ok() const { return ok_; }

    // Debounced play: ignore repeats within 800 ms.
    void play(uint16_t track) {
#if VOICE_ENABLED
        if (!ok_ || track == 0) return;
        uint32_t now = millis();
        if (track == lastTrack_ && now - lastMs_ < 800UL) return;
        lastTrack_ = track;
        lastMs_ = now;
        df_.playFolder(1, track);
#else
        (void)track;
#endif
    }

    void boot()     { play(VOICE_TRACK_BOOT); }
    void obstacle() { play(VOICE_TRACK_OBSTACLE); }
    void edge()     { play(VOICE_TRACK_EDGE); }
    void happy()    { play(VOICE_TRACK_HAPPY); }

    void loop() {
#if VOICE_ENABLED
        // Drain ACK noise so Serial3 buffer doesn't fill.
        if (ok_) while (df_.available()) df_.readType();
#endif
    }

private:
#if VOICE_ENABLED
    DFRobotDFPlayerMini df_;
#endif
    bool     ok_;
    uint16_t lastTrack_;
    uint32_t lastMs_;
};
