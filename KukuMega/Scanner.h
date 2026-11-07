// =====================================================================
// Scanner.h  -  Kuku Mega: 2.4 GHz band scanner with an NRF24L01+.
// Wiring: CE D48, CSN D49, SCK D52, MOSI D51, MISO D50 (hardware SPI).
// The Nokia LCD uses software SPI on D22-26, so there is no bus conflict.
// Non-blocking: SCAN_CH_PER_LOOP channels per loop() call (~0.3 ms each,
// RPD = received power > -64 dBm during ~130+ us listen window).
// nRF channel k = 2400 + k MHz (k = 0..125). Wi-Fi ch n centre = 2407 + 5n.
// =====================================================================
#pragma once
#include <Arduino.h>
#include <SPI.h>
#include <RF24.h>
#include "config.h"

class BandScanner {
public:
    static const uint8_t NCH = 126;

    BandScanner() : radio(NRF_CE_PIN, NRF_CSN_PIN), ok_(false), active_(false),
                    ch_(0), sweeps_(0), winSweeps_(0), endMs_(0), startMs_(0) {
        memset(hits_, 0, sizeof(hits_));
        memset(win_, 0, sizeof(win_));
    }

    bool begin() {
        ok_ = radio.begin() && radio.isChipConnected();
        if (ok_) {
            radio.setAutoAck(false);
            radio.setDataRate(RF24_2MBPS);
            radio.setPALevel(RF24_PA_MIN);
            radio.stopListening();
            radio.powerDown();          // idle until a scan is requested
        }
        return ok_;
    }

    bool start(uint16_t secs) {
        if (!ok_) return false;
        memset(hits_, 0, sizeof(hits_));
        memset(win_, 0, sizeof(win_));
        sweeps_ = 0; winSweeps_ = 0; ch_ = 0;
        memset(frame_, 0, sizeof(frame_)); frameSweeps_ = 0;
        startMs_ = millis();
        endMs_ = startMs_ + (uint32_t)secs * 1000UL;
        radio.powerUp();
        active_ = true;
        return true;
    }

    void stop() {
        if (!active_) return;
        active_ = false;
        radio.stopListening();
        radio.powerDown();
    }

    // Returns true when the timed scan just finished (caller reports).
    bool loop() {
        if (!active_) return false;
        if ((int32_t)(millis() - endMs_) >= 0) { stop(); return true; }
        for (uint8_t i = 0; i < SCAN_CH_PER_LOOP; i++) {
            // Yield to the ESP link: Serial2 has only a 64-byte RX buffer
            // (~5.5 ms at 115200), so incoming MQTT data must be drained first.
            if (Serial2.available()) break;
            radio.setChannel(ch_);
            radio.startListening();
            delayMicroseconds(140);
            if (radio.testRPD()) {
                if (hits_[ch_] < 65535) hits_[ch_]++;
                if (frame_[ch_] < 255) frame_[ch_]++;
                if (win_[ch_] < 255) win_[ch_]++;
            }
            radio.stopListening();
            if (++ch_ >= NCH) {
                ch_ = 0;
                if (sweeps_ < 65535) sweeps_++;
                if (winSweeps_ < 255) winSweeps_++;
                if (frameSweeps_ < 255) frameSweeps_++;
            }
        }
        return false;
    }

    // Build 84 bar heights (0..maxH) from the recent window, then decay it.
    // Column c covers channels [c*126/84, (c+1)*126/84) -> 1.5 ch/px, uses max.
    void buildColumns(uint8_t* cols, uint8_t n, uint8_t maxH) {
        uint8_t mx = 2;                               // floor: single hit = half bar
        for (uint8_t k = 0; k < NCH; k++) if (win_[k] > mx) mx = win_[k];
        for (uint8_t c = 0; c < n; c++) {
            uint8_t a = (uint16_t)c * NCH / n, b = (uint16_t)(c + 1) * NCH / n;
            if (b <= a) b = a + 1;
            uint8_t v = 0;
            for (uint8_t k = a; k < b && k < NCH; k++) if (win_[k] > v) v = win_[k];
            cols[c] = (uint16_t)v * maxH / mx;
        }
        for (uint8_t k = 0; k < NCH; k++) win_[k] >>= 1;    // decay
        winSweeps_ >>= 1;
    }

    // Top-N channels by hit count (pct = hits*100/sweeps).
    uint8_t top(uint8_t* chOut, uint8_t* pctOut, uint8_t n) const {
        uint8_t found = 0;
        bool used[NCH]; memset(used, 0, sizeof(used));
        for (uint8_t t = 0; t < n; t++) {
            int16_t best = -1; uint16_t bv = 0;
            for (uint8_t k = 0; k < NCH; k++)
                if (!used[k] && hits_[k] > bv) { bv = hits_[k]; best = k; }
            if (best < 0) break;
            used[best] = true;
            chOut[found] = (uint8_t)best;
            pctOut[found] = sweeps_ ? (uint8_t)min(100UL, (uint32_t)bv * 100UL / sweeps_) : 0;
            found++;
        }
        return found;
    }

    // Busiest Wi-Fi channel 1..13: sum hits within +-10 MHz of 2407+5n.
    uint8_t busiestWifi() const {
        uint32_t best = 0; uint8_t bch = 0;
        for (uint8_t n = 1; n <= 13; n++) {
            int16_t c = 7 + 5 * n;                      // nRF channel of centre
            uint32_t s = 0;
            for (int16_t k = c - 10; k <= c + 10; k++) if (k >= 0 && k < NCH) s += hits_[k];
            if (s > best) { best = s; bch = n; }
        }
        return bch;                                     // 0 = nothing heard
    }

    // Health probe: SETUP_AW register readback (isChipConnected). Not during a scan.
    // Re-inits the radio if it (re)appears after a failed begin().
    bool probe() {
        if (active_) return true;
        bool c = radio.isChipConnected();
        if (c && !ok_) begin();
        else if (!c) ok_ = false;
        return c;
    }
    // Waterfall frame: per-channel hit share since the last frame as one hex
    // nibble (0..f = 0..100 %) -> 126 chars + NUL. Resets the frame counters.
    uint8_t buildFrame(char* out) {
        uint8_t n = frameSweeps_;
        for (uint8_t k = 0; k < NCH; k++) {
            uint8_t v = n ? (uint8_t)(((uint16_t)frame_[k] * 15 + n / 2) / n) : 0;
            if (v > 15) v = 15;
            out[k] = "0123456789abcdef"[v];
        }
        out[NCH] = '\0';
        memset(frame_, 0, sizeof(frame_)); frameSweeps_ = 0;
        return n;
    }
    // Whole-scan hit % for one channel.
    uint8_t pctOf(uint8_t k) const {
        return sweeps_ ? (uint8_t)min(100UL, (uint32_t)hits_[k] * 100UL / sweeps_) : 0;
    }
    bool     isOk()     const { return ok_; }
    bool     isActive() const { return active_; }
    uint16_t sweeps()   const { return sweeps_; }
    uint16_t elapsedS() const { return (uint16_t)((millis() - startMs_) / 1000UL); }

private:
    RF24     radio;
    bool     ok_, active_;
    uint8_t  ch_;
    uint16_t sweeps_;
    uint8_t  winSweeps_;
    uint32_t endMs_, startMs_;
    uint16_t hits_[NCH];     // whole-scan counts (report)
    uint8_t  win_[NCH];      // recent window (LCD), halved every refresh
    uint8_t  frame_[NCH];    // hits since last waterfall frame
    uint8_t  frameSweeps_ = 0;
};
