// =====================================================================
// DisplayRenderer.h  —  Kuku Nokia 5110 face graphics
// Draws a Kuku face for each of the 8 supported emotions.
// Uses only Adafruit_GFX primitives — no dynamic allocation.
// =====================================================================

#pragma once

#include <Adafruit_GFX.h>
#include <Adafruit_PCD8544.h>
#include "config.h"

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

// String names — stored in PROGMEM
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

// ── emotionToString — returns PROGMEM pointer ────────────────────────
inline const char* emotionToStringP(Emotion e) {
    if ((uint8_t)e >= (uint8_t)Emotion::COUNT) e = Emotion::NEUTRAL;
    return (const char*)pgm_read_ptr(&EMOTION_STRINGS[(uint8_t)e]);
}

// ── DisplayRenderer class ─────────────────────────────────────────────
class DisplayRenderer {
public:
    DisplayRenderer() :
        lcd(LCD_CLK, LCD_DIN, LCD_DC, LCD_CE, LCD_RST),
        currentEmotion(Emotion::NEUTRAL)
    {}

    void begin() {
        lcd.begin();
        lcd.setContrast(LCD_CONTRAST);
        lcd.clearDisplay();
        lcd.display();
    }

    // Draw the face for the given emotion and cache it.
    void drawEmotion(Emotion e) {
        currentEmotion = e;
        lcd.clearDisplay();
        drawFace(e);
        lcd.display();
    }

    // Redraw the last emotion (e.g. after a display glitch).
    void redraw() {
        drawEmotion(currentEmotion);
    }

    Emotion getCurrent() const { return currentEmotion; }

    // Draw a small connection status indicator at the bottom-right.
    // 'connected' = solid dot, else hollow dot.
    void setConnectedDot(bool connected) {
        // Erase dot area (4×4 px at bottom-right of 84×48 display)
        lcd.fillRect(79, 43, 5, 5, WHITE);
        if (connected) {
            lcd.fillRect(80, 44, 3, 3, BLACK);
        } else {
            lcd.drawRect(80, 44, 3, 3, BLACK);
        }
        lcd.display();
    }

private:
    Adafruit_PCD8544 lcd;
    Emotion currentEmotion;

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
        lcd.fillCircle(cx, cy, EYE_R,   BLACK);
        lcd.fillCircle(cx, cy, EYE_R-4, WHITE);
        lcd.fillCircle(cx, cy, 2,       BLACK);
    }

    // Draw a wide-open eye (surprised) at (cx, cy).
    void drawWideEye(int16_t cx, int16_t cy) {
        lcd.fillCircle(cx, cy, EYE_R+1, BLACK);
        lcd.fillCircle(cx, cy, EYE_R-3, WHITE);
        lcd.fillCircle(cx, cy, 2,       BLACK);
    }

    // Draw half-closed eye (thinking) — top half filled.
    void drawHalfEye(int16_t cx, int16_t cy) {
        lcd.drawCircle(cx, cy, EYE_R, BLACK);
        lcd.fillRect(cx - EYE_R - 1, cy - EYE_R - 1, (EYE_R + 1) * 2 + 2, EYE_R + 2, WHITE);
        lcd.fillCircle(cx, cy, EYE_R, BLACK);
        // blank top half
        lcd.fillRect(cx - EYE_R - 1, cy - EYE_R - 1, (EYE_R + 1) * 2 + 2, EYE_R + 1, WHITE);
        lcd.drawLine(cx - EYE_R, cy, cx + EYE_R, cy, BLACK);
        lcd.fillCircle(cx, cy + 2, 2, BLACK);
    }

    // Draw closed/sleeping eye — just a horizontal line.
    void drawClosedEye(int16_t cx, int16_t cy) {
        lcd.drawLine(cx - EYE_R, cy, cx + EYE_R, cy, BLACK);
        lcd.drawLine(cx - EYE_R + 1, cy + 1, cx + EYE_R - 1, cy + 1, BLACK);
    }

    // Draw X eye (offline).
    void drawXEye(int16_t cx, int16_t cy) {
        lcd.drawLine(cx - 5, cy - 5, cx + 5, cy + 5, BLACK);
        lcd.drawLine(cx + 5, cy - 5, cx - 5, cy + 5, BLACK);
    }

    // Draw a happy arc mouth (smile) — circle with top blanked.
    void drawSmile() {
        lcd.drawCircle(MOUTH_X, MOUTH_Y - 5, 9, BLACK);
        lcd.fillRect(MOUTH_X - 10, MOUTH_Y - 14, 21, 9, WHITE); // blank upper arc
    }

    // Draw a frown (sad) — circle with bottom blanked.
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
                drawLabel(F("KUKU"));
                break;

            case Emotion::HAPPY:
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawSmile();
                drawLabel(F("HAPPY"));
                break;

            case Emotion::SAD:
                // Eyebrows angled down toward centre (sad)
                lcd.drawLine(EYE_L_X - 6, EYE_Y - 10, EYE_L_X + 4, EYE_Y - 8, BLACK);
                lcd.drawLine(EYE_R_X - 4, EYE_Y - 8, EYE_R_X + 6, EYE_Y - 10, BLACK);
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawFrown();
                drawLabel(F("SAD"));
                // Tear drops
                lcd.drawLine(EYE_L_X, EYE_Y + EYE_R, EYE_L_X, EYE_Y + EYE_R + 4, BLACK);
                break;

            case Emotion::ANGRY:
                // Angry brows — inner ends lower
                lcd.drawLine(EYE_L_X - 7, EYE_Y - 9, EYE_L_X + 5, EYE_Y - 12, BLACK);
                lcd.drawLine(EYE_L_X - 7, EYE_Y - 10, EYE_L_X + 5, EYE_Y - 13, BLACK);
                lcd.drawLine(EYE_R_X - 5, EYE_Y - 12, EYE_R_X + 7, EYE_Y - 9, BLACK);
                lcd.drawLine(EYE_R_X - 5, EYE_Y - 13, EYE_R_X + 7, EYE_Y - 10, BLACK);
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawAngryMouth();
                drawLabel(F("ANGRY"));
                break;

            case Emotion::SURPRISED:
                drawWideEye(EYE_L_X, EYE_Y);
                drawWideEye(EYE_R_X, EYE_Y);
                drawOpenMouth();
                drawLabel(F("!"));
                break;

            case Emotion::THINKING:
                drawHalfEye(EYE_L_X, EYE_Y);
                drawHalfEye(EYE_R_X, EYE_Y);
                drawFlatMouth();
                // Thought dots
                lcd.fillCircle(62, 6, 2, BLACK);
                lcd.fillCircle(68, 4, 2, BLACK);
                lcd.fillCircle(74, 2, 2, BLACK);
                drawLabel(F("THINK"));
                break;

            case Emotion::SLEEPING:
                drawClosedEye(EYE_L_X, EYE_Y);
                drawClosedEye(EYE_R_X, EYE_Y);
                drawFlatMouth();
                // ZZZ text top-right
                lcd.setTextSize(1);
                lcd.setTextColor(BLACK);
                lcd.setCursor(60, 2);
                lcd.print(F("ZZZ"));
                drawLabel(F("SLEEP"));
                break;

            case Emotion::OFFLINE:
                drawXEye(EYE_L_X, EYE_Y);
                drawXEye(EYE_R_X, EYE_Y);
                lcd.setTextSize(1);
                lcd.setTextColor(BLACK);
                lcd.setCursor(14, 38);
                lcd.print(F("OFFLINE"));
                break;

            default:
                drawNormalEye(EYE_L_X, EYE_Y);
                drawNormalEye(EYE_R_X, EYE_Y);
                drawFlatMouth();
                drawLabel(F("KUKU"));
                break;
        }
    }
};
