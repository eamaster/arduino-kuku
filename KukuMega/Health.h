// =====================================================================
// Health.h  -  Kuku Mega: reset cause capture, soft watchdog, free RAM.
// Included (once) from KukuMega.ino / WiFiMqttManager.h (single TU sketch).
// =====================================================================
#pragma once
#include <Arduino.h>
#include <avr/wdt.h>
#include <avr/interrupt.h>
#include "config.h"

// Last byte received from the ESP (any AT reply / +IPD / ping response).
static volatile uint32_t g_espLastRxMs = 0;

// Survive a software restart (not zeroed by the C runtime).
static uint8_t  g_mcusr        __attribute__((section(".noinit")));
static uint16_t g_softWdtMagic __attribute__((section(".noinit")));
static const uint16_t SOFT_WDT_MAGIC = 0xB00D;

// Runs before main()/init(): grab MCUSR and make sure no WDT is left running
// (protects against a WDT reset coming from any earlier firmware).
void kukuEarlyInit() __attribute__((naked, used, section(".init3")));
void kukuEarlyInit() {
    g_mcusr = MCUSR;
    MCUSR = 0;
    wdt_disable();
}

// Classify reset: "wdt" (our soft watchdog), "power", "ext", "brownout",
// "jtag", "hwwdt", "soft" (jump to 0 without flags).
static const char* resetCauseP() {
    static bool done = false;
    static const char* c = nullptr;
    if (!done) {
        done = true;
        if (g_softWdtMagic == SOFT_WDT_MAGIC)  c = PSTR("wdt");
        else if (g_mcusr & _BV(PORF))          c = PSTR("power");
        else if (g_mcusr & _BV(BORF))          c = PSTR("brownout");
        else if (g_mcusr & _BV(EXTRF))         c = PSTR("ext");
        else if (g_mcusr & _BV(WDRF))          c = PSTR("hwwdt");
        else if (g_mcusr & _BV(JTRF))          c = PSTR("jtag");
        else                                   c = PSTR("soft");
        g_softWdtMagic = 0;
    }
    return c;
}

static int freeRam() {
    extern int __heap_start, *__brkval;
    int v;
    return (int)&v - (__brkval == 0 ? (int)&__heap_start : (int)__brkval);
}

// ── Soft watchdog ────────────────────────────────────────────────────
static volatile uint8_t g_wdtTicks = 0;
static inline void kukuFeed() { g_wdtTicks = 0; }

#if SOFT_WDT_ENABLED
ISR(WDT_vect) {
    if (++g_wdtTicks < SOFT_WDT_TICKS) return;
    g_softWdtMagic = SOFT_WDT_MAGIC;
    // Quiesce interrupt sources the app enabled, then restart from 0.
    WDTCSR = _BV(WDCE) | _BV(WDE);
    WDTCSR = 0;
    UCSR0B = 0; UCSR1B = 0; UCSR2B = 0; UCSR3B = 0;
    TIMSK1 = 0; TIMSK2 = 0; TIMSK3 = 0; TIMSK4 = 0; TIMSK5 = 0;
    SPCR = 0; ADCSRA = 0; EIMSK = 0; PCICR = 0;
    asm volatile("jmp 0");
}

static void softWdtBegin() {
    cli();
    wdt_reset();
    MCUSR &= ~_BV(WDRF);
    WDTCSR = _BV(WDCE) | _BV(WDE);
    WDTCSR = _BV(WDIE) | _BV(WDP3) | _BV(WDP0);   // interrupt only, ~8 s
    g_wdtTicks = 0;
    sei();
}
#else
static void softWdtBegin() {}
#endif
