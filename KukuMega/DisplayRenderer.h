// =====================================================================
// DisplayRenderer.h  --  Kuku Nokia 5110 face graphics
// Draws a Kuku face for each of the 8 supported emotions.
// Uses only Adafruit_GFX primitives -- no dynamic allocation.
// =====================================================================

#pragma once

#include <Adafruit_GFX.h>
#include <Adafruit_PCD8544.h>
#include "config.h"

void kukuServoIdle();

// ── Emotion enum ──────────────────────────────────────────────────────
enum class Emotion : uint8_t {
    NEUTRAL   = 0,
    HAPPY     = 1,
    SAD       = 2,
    ANGRY     = 3,
    SURPRISED = 4,
    THINKING  = 5,
    SLEEPING  = 6,
    OFFLINE   = 7,
    COUNT     = 8
};

// String names -- stored in PROGMEM
static const char EM_STR_NEUTRAL[]   PROGMEM = "neutral";
static const char EM_STR_HAPPY[]     PROGMEM = "happy";
static const char EM_STR_SAD[]       PROGMEM = "sad";
static const char EM_STR_ANGRY[]     PROGMEM = "angry";
static const char EM_STR_SURPRISED[] PROGMEM = "surprised";
static const char EM_STR_THINKING[]  PROGMEM = "thinking";
static const char EM_STR_SLEEPING[]  PROGMEM = "sleeping";
static const char EM_STR_OFFLINE[]   PROGMEM = "offline";

static const char * const EMOTION_STRINGS[] PROGMEM = {
    EM_STR_NEUTRAL,
    EM_STR_HAPPY,
    EM_STR_SAD,
    EM_STR_ANGRY,
    EM_STR_SURPRISED,
    EM_STR_THINKING,
    EM_STR_SLEEPING,
    EM_STR_OFFLINE
};

// ── Parse a C-string into an Emotion enum ─────────────────────────────
// Returns NEUTRAL on unknown name. Returns false if not found.
inline bool emotionFromString(const char* s, Emotion& out) {
    char buf[12];
    for (uint8_t i = 0; i < (uint8_t)Emotion::COUNT; i++) {
        strncpy_P(buf, (PGM_P)pgm_read_ptr(&EMOTION_STRINGS[i]), sizeof(buf));
        buf[sizeof(buf)-1] = '\0';
        if (strncmp(s, buf, sizeof(buf)) == 0) {
            out = (Emotion)i;
            return true;
        }
    }
    return false;
}

// ── emotionToString -- returns PROGMEM pointer ────────────────────────
inline const char* emotionToStringP(Emotion e) {
    if ((uint8_t)e >= (uint8_t)Emotion::COUNT) e = Emotion::NEUTRAL;
    return (const char*)pgm_read_ptr(&EMOTION_STRINGS[(uint8_t)e]);
}

// ── DisplayRenderer class ─────────────────────────────────────────────
class DisplayRenderer {
public:
    DisplayRenderer() :
        lcd(LCD_CLK, LCD_DIN, LCD_DC, LCD_CE, LCD_RST),
        currentEmotion(Emotion::NEUTRAL),
        tempDeci(TEMP_NONE),
        lightPct(-1),
        scanMode(false)
    {}

    void begin() {
        lcd.begin();
        lcd.setContrast(LCD_CONTRAST);
        lcd.setTextWrap(false);          // never wrap small readouts
        lcd.clearDisplay();
        show();
    }

    // Draw the face for the given emotion and cache it.
    void drawEmotion(Emotion e) {
        currentEmotion = e;
        blinkClosed_ = false; pendingDouble_ = false;  // full redraw cancels a blink
        if (scanMode) return;            // face cached; shown after the scan
        uint32_t t0 = micros();
        lcd.clearDisplay();
        if (sayActive_) drawSpeech(); else drawFace(e);
        kukuServoIdle();
        drawTempText();
        drawLightText();
        drawHealthFlag();
        drawRobot();
        drawDot();
        drawProx();
        kukuServoIdle();
        show();
        lastDrawUs_ = micros() - t0;
    }

    // ── Speech bubble: 3 lines x 14 chars (y12/21/30), tail to bottom-right.
    // text: printable ASCII only (sanitised here), '|' = forced line break,
    // word-wrapped, capped at SAY_MAX_CHARS. Non-blocking: loop() expires it.
    static const uint8_t SAY_LINES = 3, SAY_COLS = 14, SAY_MAX_CHARS = 48;
    void say(const char* text, uint16_t secs) {
        uint8_t li = 0, col = 0;
        memset(sayBuf_, 0, sizeof(sayBuf_));
        // copy + sanitise
        char src[SAY_MAX_CHARS + 1]; uint8_t n = 0;
        for (const char* p = text; *p && n < SAY_MAX_CHARS; p++) {
            char c = *p;
            if (c == '\\' && p[1] == 'n') { c = '|'; p++; }
            if (c != '|' && (c < 0x20 || c > 0x7e)) c = ' ';
            src[n++] = c;
        }
        src[n] = 0;
        // word wrap
        uint8_t i = 0;
        while (i < n && li < SAY_LINES) {
            if (src[i] == '|') { li++; col = 0; i++; continue; }
            if (src[i] == ' ' && col == 0) { i++; continue; }
            uint8_t w = 0; while (i + w < n && src[i + w] != ' ' && src[i + w] != '|') w++;
            uint8_t need = w + (col ? 1 : 0);
            if (col + need > SAY_COLS) {
                if (col == 0) {                    // word longer than a line: hard split
                    memcpy(sayBuf_[li], src + i, SAY_COLS); i += SAY_COLS; li++; continue;
                }
                li++; col = 0; continue;
            }
            if (col) sayBuf_[li][col++] = ' ';
            memcpy(&sayBuf_[li][col], src + i, w); col += w; i += w;
            while (i < n && src[i] == ' ') i++;
        }
        if (secs < 2) secs = 2;
        if (secs > 120) secs = 120;
        sayUntil_ = millis() + (uint32_t)secs * 1000UL;
        sayActive_ = true;
        blinkClosed_ = false;
        drawEmotion(currentEmotion);
    }
    bool sayActive() const { return sayActive_; }
    // Drop speech bubble without waiting for Serial2 to go idle (MQTT AT traffic
    // otherwise keeps canDraw=false and ST/SP strip sticks forever).
    void clearSay() {
        sayActive_ = false;
        sayUntil_ = 0;
    }
    uint32_t lastDrawUs() const { return lastDrawUs_; }

    // Non-blocking housekeeping: speech timeout + natural blinking.
    // canDraw = false while ESP bytes are waiting (64 B UART buffer).
    void loop(bool canDraw) {
        uint32_t now = millis();
        if (sayActive_ && (int32_t)(now - sayUntil_) >= 0) {
            // Always expire; redraw when UART is free so CIPSTART spam cannot pin ST strip.
            sayActive_ = false;
            if (!canDraw) return;
            drawEmotion(currentEmotion); return;
        }
        if (scanMode || sayActive_ || !blinkable(currentEmotion)) {
            if (blinkClosed_) { blinkClosed_ = false; if (!scanMode) drawEmotion(currentEmotion); }
            nextBlinkMs_ = now + 2000UL + random(5000);
            return;
        }
        if ((int32_t)(now - nextBlinkMs_) < 0 || !canDraw) return;
        if (!blinkClosed_) {                           // close
            blinkClosed_ = true; drawEyesOnly(); blinks_++;
            nextBlinkMs_ = now + 120 + random(31);     // 120-150 ms closed
        } else {                                       // open
            blinkClosed_ = false; drawEyesOnly();
            if (pendingDouble_) { pendingDouble_ = false; nextBlinkMs_ = now + 2000UL + random(5000); }
            else if (random(100) < 18) { pendingDouble_ = true; nextBlinkMs_ = now + 160 + random(60); }
            else nextBlinkMs_ = now + 2000UL + random(5000);   // 2-7 s
        }
    }

    // Health indicator: '!' bottom-left (x0..4, y40..47) when a module is
    // down. Face labels are centred (max 9 chars = x15..68), so no overlap,
    // and the top line (temp left, L##% right) is untouched.
    void setHealthFlag(bool bad) {
        if (bad == healthBad) return;
        healthBad = bad;
        if (scanMode) return;
        lcd.fillRect(0, 40, 6, 8, WHITE);
        drawHealthFlag();
        show();
    }

    // ── 2.4 GHz scan bar graph ──────────────────────────────────────────
    // Top line: temp (x0..26) + light (x61..83). Bars y8..39 (32 px), 84 cols
    // (1.5 nRF ch/px). Bottom line y40..47: "2400" left, "2525" right.
    static const uint8_t SCAN_H = 32;
    void enterScan() { scanMode = true; }
    void exitScan()  { scanMode = false; drawEmotion(currentEmotion); }
    bool inScan() const { return scanMode; }
    void drawScan(const uint8_t* cols) {
        lcd.clearDisplay();
        drawTempText();
        drawLightText();
        for (uint8_t x = 0; x < 84; x++) {
            uint8_t h = cols[x] > SCAN_H ? SCAN_H : cols[x];
            if (h) lcd.drawFastVLine(x, 40 - h, h, BLACK);
        }
        lcd.drawFastHLine(0, 39, 84, BLACK);      // baseline
        lcd.setTextSize(1);
        lcd.setTextColor(BLACK);
        lcd.setCursor(0, 41);  lcd.print(F("2400"));
        lcd.setCursor(60, 41); lcd.print(F("2525"));
        show();
    }

    // Small light readout "L45%" top-right, right-aligned (max x61..83, y0..6;
    // capped at 99 so it never reaches the angry brow at x<=60). Clear of the eyes
    // (top y9), angry/sad right brows (y>=7 at x>=61); THINKING dots and
    // SLEEPING "ZZZ" were moved to top-centre. Redraw only on change >= 2 %.
    void setLight(uint8_t pct) {
#if SHOW_LIGHT_ON_LCD
        if (pct > 99) pct = 99;            // keep to 4 chars
        if (lightPct >= 0 && abs((int)pct - lightPct) < 2) return;
        lightPct = pct;
        lcd.fillRect(61, 0, 23, 7, WHITE);
        drawLightText();
        show();
#else
        (void)pct;
#endif
    }

    // Update the small temperature readout (top-left). Redraws only when the
    // value changes by >= 0.1 C. Area x0..26, y0..6 is clear of all faces.
    void setTemp(float c) {
#if SHOW_TEMP_ON_LCD
        int16_t d = (int16_t)(c * 10.0f + (c >= 0 ? 0.5f : -0.5f));
        if (d == tempDeci) return;
        tempDeci = d;
        lcd.fillRect(0, 0, 27, 7, WHITE);
        drawTempText();
        show();
#else
        (void)c;
#endif
    }

    // Redraw the last emotion (e.g. after a display glitch).
    void redraw() {
        drawEmotion(currentEmotion);
    }

    Emotion getCurrent() const { return currentEmotion; }

    // Draw a small connection status indicator at the bottom-right.
    // 'connected' = solid dot, else hollow dot.
    void setProx(bool on) {
        if (on == prox_) return;
        prox_ = on;
        if (scanMode) return;
        lcd.fillRect(73, 41, 5, 7, WHITE); drawProx(); show();
    }
    void setConnectedDot(bool connected) {
        connected_ = connected;
        if (scanMode) return;            // dot area holds the "2525" label
        // Erase dot area (4×4 px at bottom-right of 84×48 display)
        lcd.fillRect(79, 43, 5, 5, WHITE);
        if (connected) {
            lcd.fillRect(80, 44, 3, 3, BLACK);
        } else {
            lcd.drawRect(80, 44, 3, 3, BLACK);
        }
        show();
    }

    // Fast full-frame push: D30..D34 are PORTC7..3 (or legacy D22..D26 PORTA0..4), so the 504-byte
    // buffer is clocked out with sbi/cbi (~3 ms) instead of BusIO's
    // digitalWrite soft-SPI (~63 ms measured), keeping Serial2's 64-byte RX
    // buffer safe during blinks/redraws. Falls back to lcd.display().
    void show() {
        uint32_t t0 = micros();
        showRaw();
        lastPushUs_ = micros() - t0;
    }
    uint32_t lastPushUs() const { return lastPushUs_; }
    uint16_t blinks() const { return blinks_; }
    uint8_t  dbgEmotion() const { return (uint8_t)currentEmotion | (sayActive_ << 4) | (scanMode << 5); }
    void showRaw() {
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
#if LCD_RST == 30 && LCD_CE == 31 && LCD_DC == 32 && LCD_DIN == 33 && LCD_CLK == 34
        // D30..D34 = PORTC7..PORTC3 (RST,CE,DC,DIN,CLK).
        extern uint8_t pcd8544_buffer[];
        PORTC &= ~_BV(3);                 // CLK idle low (D34)
        PORTC &= ~_BV(6);                 // CE low (D31)
        PORTC &= ~_BV(5);                 // DC low: commands (D32)
        fastByte(0x21); fastByte(0x14);                  // ext, bias 1:48
        fastByte(0x80 | (LCD_CONTRAST & 0x7F));          // Vop
        fastByte(0x20); fastByte(0x0C);                  // basic, normal display
        fastByte(0x40); fastByte(0x80);   // Y=0, X=0
        PORTC |= _BV(5);                  // DC high: data
        for (uint16_t i = 0; i < 504; i++) {
            if ((i & 63) == 0) kukuServoIdle();
            fastByte(pcd8544_buffer[i]);
        }
        PORTC |= _BV(6);                  // CE high
        return;
#elif LCD_RST == 22 && LCD_CE == 23 && LCD_DC == 24 && LCD_DIN == 25 && LCD_CLK == 26
        extern uint8_t pcd8544_buffer[];
        PORTA &= ~_BV(4);
        PORTA &= ~_BV(1);
        PORTA &= ~_BV(2);
        fastByte(0x21); fastByte(0x14);
        fastByte(0x80 | (LCD_CONTRAST & 0x7F));
        fastByte(0x20); fastByte(0x0C);
        fastByte(0x40); fastByte(0x80);
        PORTA |= _BV(2);
        for (uint16_t i = 0; i < 504; i++) {
            if ((i & 63) == 0) kukuServoIdle();
            fastByte(pcd8544_buffer[i]);
        }
        PORTA |= _BV(1);
        return;
#endif
#endif
        lcd.display();
    }
    static inline void fastByte(uint8_t b) {
        for (uint8_t m = 0x80; m; m >>= 1) {
#if LCD_RST == 30 && LCD_CE == 31 && LCD_DC == 32 && LCD_DIN == 33 && LCD_CLK == 34
            if (b & m) PORTC |= _BV(4); else PORTC &= ~_BV(4);   // DIN D33
            __asm__ __volatile__("nop\n nop\n nop\n nop\n");
            PORTC |= _BV(3);                                       // CLK D34
            __asm__ __volatile__("nop\n nop\n nop\n nop\n nop\n nop\n");
            PORTC &= ~_BV(3);
            __asm__ __volatile__("nop\n nop\n nop\n nop\n");
#else
            if (b & m) PORTA |= _BV(3); else PORTA &= ~_BV(3);
            __asm__ __volatile__("nop\n nop\n nop\n nop\n");   // ~250ns data setup (PCD8544 <=4MHz)
            PORTA |= _BV(4);
            __asm__ __volatile__("nop\n nop\n nop\n nop\n nop\n nop\n");
            PORTA &= ~_BV(4);
            __asm__ __volatile__("nop\n nop\n nop\n nop\n");
#endif
        }
    }

private:
    Adafruit_PCD8544 lcd;
    bool prox_ = false;
    Emotion currentEmotion;
    static const int16_t TEMP_NONE = -32768;
    int16_t tempDeci;   // temperature in 0.1 C, TEMP_NONE = no reading
    int8_t  lightPct;   // last shown light %, -1 = none
    bool    scanMode;   // bar graph instead of face
    bool    healthBad = false;
    bool    connected_ = false;
    bool    blinkClosed_ = false, pendingDouble_ = false, sayActive_ = false;
    uint16_t blinks_ = 0;
    uint32_t nextBlinkMs_ = 4000, sayUntil_ = 0, lastDrawUs_ = 0, lastPushUs_ = 0;
    char    sayBuf_[3][15];

    static bool blinkable(Emotion e) {
        return e != Emotion::SLEEPING && e != Emotion::OFFLINE;
    }
    // Blink frame, done directly on the 504-byte frame buffer (GFX primitives
    // cost ~30 ms here): closing saves pages 1..3 (y8..31), clears the eye
    // boxes and draws the lid lines; opening restores the saved bytes.
    uint8_t blinkSave_[3 * 84];
    static inline void bufPx(uint8_t* b, int16_t x, int16_t y, bool on) {
        if (x < 0 || x > 83 || y < 0 || y > 47) return;
        uint8_t* p = b + (y >> 3) * 84 + x; uint8_t m = 1 << (y & 7);
        if (on) *p |= m; else *p &= ~m;
    }
    void drawEyesOnly() {
        extern uint8_t pcd8544_buffer[];
        uint32_t t0 = micros();
        if (blinkClosed_) {
            memcpy(blinkSave_, pcd8544_buffer + 84, sizeof(blinkSave_));
            int16_t r = (currentEmotion == Emotion::SURPRISED) ? EYE_R + 1 : EYE_R;
            const int16_t cxs[2] = { EYE_L_X, EYE_R_X };
            for (uint8_t e = 0; e < 2; e++) {
                int16_t cx = cxs[e];
                for (int16_t y = EYE_Y - r; y <= EYE_Y + r; y++)
                    for (int16_t x = cx - r - 1; x <= cx + r + 1; x++) bufPx(pcd8544_buffer, x, y, false);
                for (int16_t x = cx - EYE_R; x <= cx + EYE_R; x++) bufPx(pcd8544_buffer, x, EYE_Y, true);
                for (int16_t x = cx - EYE_R + 1; x <= cx + EYE_R - 1; x++) bufPx(pcd8544_buffer, x, EYE_Y + 1, true);
            }
            if (currentEmotion == Emotion::SAD)        // keep the tear
                for (int16_t y = EYE_Y + EYE_R; y <= EYE_Y + EYE_R + 4; y++) bufPx(pcd8544_buffer, EYE_L_X, y, true);
        } else {
            memcpy(pcd8544_buffer + 84, blinkSave_, sizeof(blinkSave_));
        }
        show();
        lastDrawUs_ = micros() - t0;
    }
    // IR proximity indicator: small ')' arc left of the connection dot (x74..77,y42..47)
    void drawProx() {
        if (!prox_) return;
        lcd.drawPixel(74, 42, BLACK); lcd.drawFastVLine(75, 43, 3, BLACK); lcd.drawPixel(74, 46, BLACK);
        lcd.drawPixel(76, 41, BLACK); lcd.drawFastVLine(77, 42, 5, BLACK); lcd.drawPixel(76, 47, BLACK);
    }
    void drawDot() {
        if (connected_) lcd.fillRect(80, 44, 3, 3, BLACK); else lcd.drawRect(80, 44, 3, 3, BLACK);
    }
    void drawSpeech() {
        // bubble: rounded box y9..40, tail at x62..70 down to y46
        lcd.drawRoundRect(0, 9, 84, 32, 3, BLACK);
        lcd.fillTriangle(62, 40, 70, 40, 72, 46, BLACK);
        lcd.drawLine(63, 40, 69, 40, WHITE);
        lcd.setTextSize(1); lcd.setTextColor(BLACK);
        // 14 chars = 83 px: start at x0; the box border column is reused by
        // the glyph spacing column, so text is drawn after the border.
        for (uint8_t l = 0; l < 3; l++) {
            uint8_t len = strlen(sayBuf_[l]);
            int16_t x = (84 - (int16_t)len * 6 + 1) / 2; if (x < 1) x = 1;
            lcd.fillRect(x - 1, 12 + l * 9 - 1, len * 6 + 1, 9, WHITE);
            lcd.setCursor(x, 12 + l * 9); lcd.print(sayBuf_[l]);
        }
    }

public:
    // Robot status strip, bottom row x6..72: e.g. "45c C D" (L/C/R = servo angle)
    void setRobot(uint16_t cm, uint8_t ang, char st) {
        if (cm == rbCm_ && ang == rbAng_ && st == rbSt_) return;
        rbCm_ = cm; rbAng_ = ang; rbSt_ = st; rbOn_ = true;
        if (scanMode) return;
        lcd.fillRect(6, 40, 66, 8, WHITE); drawRobot(); show();
    }
    void drawRobot() {
        if (!rbOn_) return;
        char b[14];
        if (rbCm_ == 0) snprintf_P(b, sizeof(b), PSTR("--c %s %c"), (rbAng_ < 45) ? "L" : (rbAng_ > 135) ? "R" : "C", rbSt_);
        else snprintf_P(b, sizeof(b), PSTR("%uc %s %c"), rbCm_, (rbAng_ < 45) ? "L" : (rbAng_ > 135) ? "R" : "C", rbSt_);
        lcd.setTextSize(1); lcd.setTextColor(BLACK);
        lcd.setCursor(8, 41); lcd.print(b);
    }
private:
    uint16_t rbCm_ = 0xFFFF; uint8_t rbAng_ = 0; char rbSt_ = 0; bool rbOn_ = false;

    void drawHealthFlag() {
        if (!healthBad) return;
        lcd.setTextSize(1);
        lcd.setTextColor(BLACK);
        lcd.setCursor(0, 40);
        lcd.print('!');
    }

    void drawLightText() {
#if SHOW_LIGHT_ON_LCD
        if (lightPct < 0) return;
        char buf[6];
        buf[0] = 'L';
        itoa(lightPct, buf + 1, 10);
        strcat(buf, "%");
        lcd.setTextSize(1);
        lcd.setTextColor(BLACK);
        // Right-align: last glyph column at x83 (glyph 5 px + 1 px spacing).
        int16_t n = (int16_t)strlen(buf);
        lcd.setCursor(84 - n * 6 + 1, 0);    // "L99%" -> x61..83, "L5%" -> x67..83
        lcd.print(buf);
#endif
    }

    // Draw e.g. "31.7" + small degree ring at top-left (max ~27 px wide).
    void drawTempText() {
#if SHOW_TEMP_ON_LCD
        if (tempDeci == TEMP_NONE) return;
        char buf[8];
        if (tempDeci > -100 && tempDeci < 1000) {
            dtostrf(tempDeci / 10.0f, 1, 1, buf);   // "31.7" / "-5.2"
        } else {
            itoa((tempDeci + (tempDeci >= 0 ? 5 : -5)) / 10, buf, 10); // "105"
        }
        lcd.setTextSize(1);
        lcd.setTextColor(BLACK);
        lcd.setCursor(0, 0);
        lcd.print(buf);
        int16_t x = (int16_t)strlen(buf) * 6;       // degree sign after text
        lcd.drawCircle(x + 1, 1, 1, BLACK);
#endif
    }

    // ── LCD dimensions ────────────────────────────────────────────────
    // 84 × 48 px.  Eye centres chosen to look balanced.
    static const int16_t EYE_L_X = 25;
    static const int16_t EYE_R_X = 59;
    static const int16_t EYE_Y   = 18;
    static const int16_t EYE_R   = 8;   // outer radius
    static const int16_t MOUTH_X = 42;  // horizontal centre of mouth
    static const int16_t MOUTH_Y = 35;

    // ── Primitive helpers ─────────────────────────────────────────────

    // Draw a standard iris-and-pupil eye at (cx, cy).
    void drawNormalEye(int16_t cx, int16_t cy) {
        if (blinkClosed_) { drawClosedEye(cx, cy); return; }
        lcd.fillCircle(cx, cy, EYE_R,   BLACK);
        lcd.fillCircle(cx, cy, EYE_R-4, WHITE);
        lcd.fillCircle(cx, cy, 2,       BLACK);
    }

    // Draw a wide-open eye (surprised) at (cx, cy).
    void drawWideEye(int16_t cx, int16_t cy) {
        if (blinkClosed_) { drawClosedEye(cx, cy); return; }
        lcd.fillCircle(cx, cy, EYE_R+1, BLACK);
        lcd.fillCircle(cx, cy, EYE_R-3, WHITE);
        lcd.fillCircle(cx, cy, 2,       BLACK);
    }

    // Draw half-closed eye (thinking) -- top half filled.
    void drawHalfEye(int16_t cx, int16_t cy) {
        if (blinkClosed_) { drawClosedEye(cx, cy); return; }
        lcd.drawCircle(cx, cy, EYE_R, BLACK);
        lcd.fillRect(cx - EYE_R - 1, cy - EYE_R - 1, (EYE_R + 1) * 2 + 2, EYE_R + 2, WHITE);
        lcd.fillCircle(cx, cy, EYE_R, BLACK);
        // blank top half
        lcd.fillRect(cx - EYE_R - 1, cy - EYE_R - 1, (EYE_R + 1) * 2 + 2, EYE_R + 1, WHITE);
        lcd.drawLine(cx - EYE_R, cy, cx + EYE_R, cy, BLACK);
        lcd.fillCircle(cx, cy + 2, 2, BLACK);
    }

    // Draw closed/sleeping eye -- just a horizontal line.
    void drawClosedEye(int16_t cx, int16_t cy) {
        lcd.drawLine(cx - EYE_R, cy, cx + EYE_R, cy, BLACK);
        lcd.drawLine(cx - EYE_R + 1, cy + 1, cx + EYE_R - 1, cy + 1, BLACK);
    }

    // Draw X eye (offline).
    void drawXEye(int16_t cx, int16_t cy) {
        lcd.drawLine(cx - 5, cy - 5, cx + 5, cy + 5, BLACK);
        lcd.drawLine(cx + 5, cy - 5, cx - 5, cy + 5, BLACK);
    }

    // Small drawn "z" (size w), top-left corner (x, y).
    void drawZ(int16_t x, int16_t y, int16_t w) {
        lcd.drawLine(x, y, x + w, y, BLACK);
        lcd.drawLine(x + w, y, x, y + w, BLACK);
        lcd.drawLine(x, y + w, x + w, y + w, BLACK);
    }

    // Draw a happy arc mouth (smile) -- circle with top blanked.
    void drawSmile() {
        lcd.drawCircle(MOUTH_X, MOUTH_Y - 5, 9, BLACK);
        lcd.fillRect(MOUTH_X - 10, MOUTH_Y - 14, 21, 9, WHITE); // blank upper arc
    }

    // Draw a frown (sad) -- circle with bottom blanked.
    void drawFrown() {
        lcd.drawCircle(MOUTH_X, MOUTH_Y + 3, 8, BLACK);
        lcd.fillRect(MOUTH_X - 10, MOUTH_Y + 3, 21, 9, WHITE); // blank lower arc
    }

    // Draw a flat/neutral mouth.
    void drawFlatMouth() {
        lcd.drawLine(MOUTH_X - 7, MOUTH_Y, MOUTH_X + 7, MOUTH_Y, BLACK);
    }

    // Draw a small open-oval mouth (surprised).
    void drawOpenMouth() {
        lcd.drawCircle(MOUTH_X, MOUTH_Y - 1, 5, BLACK);
        lcd.fillCircle(MOUTH_X, MOUTH_Y - 1, 3, WHITE);
    }

    // Draw a tight straight mouth with corners down (angry).
    void drawAngryMouth() {
        lcd.drawLine(MOUTH_X - 7, MOUTH_Y - 1, MOUTH_X + 7, MOUTH_Y - 1, BLACK);
        lcd.drawLine(MOUTH_X - 7, MOUTH_Y,     MOUTH_X + 7, MOUTH_Y,     BLACK);
    }

    // Draw label at bottom-centre.
    void drawLabel(const __FlashStringHelper* label) {
        lcd.setTextSize(1);
        lcd.setTextColor(BLACK);
        // Centre the label: each char is 6 px wide.
        uint8_t len = 0;
        const char* p = (const char*)label;
        while (pgm_read_byte(p++)) len++;
        int16_t x = (84 - len * 6) / 2;
        lcd.setCursor(x, 40);
        lcd.print(label);
    }

    // ── Emotion face dispatcher ───────────────────────────────────────
    void drawFace(Emotion e) {
        switch (e) {
            case Emotion::NEUTRAL:
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawFlatMouth();
                break;

            case Emotion::HAPPY:
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawSmile();
                break;

            case Emotion::SAD:
                // Eyebrows angled down toward centre (sad)
                lcd.drawLine(EYE_L_X - 6, EYE_Y - 10, EYE_L_X + 4, EYE_Y - 8, BLACK);
                lcd.drawLine(EYE_R_X - 4, EYE_Y - 8, EYE_R_X + 6, EYE_Y - 10, BLACK);
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawFrown();
                // Tear drops
                lcd.drawLine(EYE_L_X, EYE_Y + EYE_R, EYE_L_X, EYE_Y + EYE_R + 4, BLACK);
                break;

            case Emotion::ANGRY:
                // Angry brows -- inner ends lower
                lcd.drawLine(EYE_L_X - 7, EYE_Y - 9, EYE_L_X + 5, EYE_Y - 12, BLACK);
                lcd.drawLine(EYE_L_X - 7, EYE_Y - 10, EYE_L_X + 5, EYE_Y - 13, BLACK);
                lcd.drawLine(EYE_R_X - 5, EYE_Y - 12, EYE_R_X + 7, EYE_Y - 9, BLACK);
                lcd.drawLine(EYE_R_X - 5, EYE_Y - 13, EYE_R_X + 7, EYE_Y - 10, BLACK);
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawAngryMouth();
                break;

            case Emotion::SURPRISED:
                drawWideEye(EYE_L_X, EYE_Y);
                drawWideEye(EYE_R_X, EYE_Y);
                drawOpenMouth();
                break;

            case Emotion::THINKING:
                drawHalfEye(EYE_L_X, EYE_Y);
                drawHalfEye(EYE_R_X, EYE_Y);
                drawFlatMouth();
                // Thought dots
                // (top-centre, between eyes, to leave top-right for light)
                lcd.fillCircle(37, 7, 1, BLACK);
                lcd.fillCircle(42, 5, 2, BLACK);
                lcd.fillCircle(48, 3, 2, BLACK);
                break;

            case Emotion::SLEEPING:
                drawClosedEye(EYE_L_X, EYE_Y);
                drawClosedEye(EYE_R_X, EYE_Y);
                drawFlatMouth();
                // Drawn "z z" rising top-centre (no text glyphs)
                drawZ(35, 7, 3); drawZ(41, 4, 4); drawZ(48, 1, 5);
                break;

            case Emotion::OFFLINE:
                drawXEye(EYE_L_X, EYE_Y);
                drawXEye(EYE_R_X, EYE_Y);
                // Wavy "dizzy" mouth instead of the OFFLINE label
                for (int8_t i = -8; i < 8; i += 4) {
                    lcd.drawLine(MOUTH_X + i, MOUTH_Y, MOUTH_X + i + 2, MOUTH_Y - 2, BLACK);
                    lcd.drawLine(MOUTH_X + i + 2, MOUTH_Y - 2, MOUTH_X + i + 4, MOUTH_Y, BLACK);
                }
                break;

            default:
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawFlatMouth();
                break;
        }
    }
};
