// =====================================================================
// RobotNav.h -- obstacle avoidance + cliff priority for Kuku chassis.
// HY-SRF05 on D24/D26, US pan servo on D10 (SERVO_2), TCRT5000 cliff on D28,
// HW-201 IR D23 (down-facing ground/cliff, NOT front bumper) via IrProx +
// TCRT5000 D28 cliff; motors via ChassisMotors; US obstacle stop/scan/turn.
// Non-blocking state machine driven from loop().
//
// Servo wiring (proven): VCC from MB102 5V, GND common, signal D10 / SERVO_2.
// SERVO_CONTINUOUS (MG90S 360): 1000us=CW, 1500us=STOP, 2000us=CCW (speed).
//   Look-around = ~270deg FOV bursts (135 L/R from center) then hard STOP 1500 + ping.
//   NEVER hold 1000/2000 for seconds (that multi-spins). Calibrate SERVO_BURST_MS_*.
// SERVO_180: positional 1000=0 / 1500=90 / 2000=180 angle holds (swap horn first).
//
// Servo.h NEVER used. SERVO_2/D10 bit-bang (PulseTest twin).
// Mega D10 == PB4 == Timer2 OC2A -- COM2A cleared so PWM cannot steal the pin.
// AFMotor deferred until chassis drive. Scan/idle pan use BLOCKING PulseTest frames
// so WiFi AT delays cannot starve the 50 Hz train mid-move.
// =====================================================================
#pragma once
#include <Arduino.h>
#include "config.h"
#include "ServoPulse.h"
#include "Motors.h"
#include "Voice.h"
#include "IR.h"
#include "Buzzer.h"

enum class NavState : uint8_t {
    IDLE = 0,
    DRIVE,
    STOPPED,
    SCAN_LEFT,
    SCAN_CENTER,
    SCAN_RIGHT,
    DECIDE,
    REVERSE,
    TURN_LEFT,
    TURN_RIGHT,
    CLIFF_REVERSE,
    CLIFF_HOLD,      // motors STOP until ground returns (desk/open-air)
    MANUAL_MOVE      // timed manual fwd/back/left/right
};

// AUTO priority: emergency stop > cliff (D23|D28) > US obstacle > cruise.
// MANUAL: cmds drive without auto-nav until auto on or timeout; cliff e-stops unless mtest.
enum class RobotMode : uint8_t { OFF = 0, AUTO = 1, MANUAL = 2 };

class RobotNav {
public:
    RobotNav() : st_(NavState::IDLE), mode_(RobotMode::OFF), enabled_(false),
                 distC_(0), distL_(0), distR_(0),
                 stateUntil_(0), lastTick_(0), lastPhrase_(0),
                 servoCmd_(SERVO_ANGLE_CENTER),
                 pulseUs_(SERVO_US_STOP), nextPulseUs_(0),
                 idleScanNext_(0) {}

    void begin(IrProx* ir, VoicePlayer* voice) {
        ir_ = ir;
        voice_ = voice;
        pinMode(US_TRIG_PIN, OUTPUT);
        digitalWrite(US_TRIG_PIN, LOW);
        pinMode(US_ECHO_PIN, INPUT);
        pinMode(CLIFF_PIN, INPUT_PULLUP);
        motors_.begin();
        servoClaimPin(SERVO_PIN);
        pulseUs_ = SERVO_US_STOP;
        servoCmd_ = SERVO_ANGLE_CENTER;
#if ROBOT_AUTOSTART
        mode_ = RobotMode::AUTO;
        enabled_ = true;
        st_ = NavState::DRIVE;
        motors_.forward();
#else
        mode_ = RobotMode::OFF;
        enabled_ = false;
        st_ = NavState::IDLE;
        motors_.stop();
#endif
    }

    void setEnabled(bool on) {
        setMode(on ? RobotMode::AUTO : RobotMode::OFF);
    }

    void setMode(RobotMode m) {
        // Re-asserting MANUAL must NOT stop an in-flight timed fwd (MQTT often
        // sends mode=manual with every action).
        if (m == mode_ && m == RobotMode::MANUAL) {
            touchManual_();
            return;
        }
        RobotMode prev = mode_;
        mode_ = m;
        enabled_ = (m == RobotMode::AUTO);
        benchIgnoreCliff_ = false;
        manualUntil_ = 0;
        if (m == RobotMode::OFF) {
            motors_.stop();
            st_ = NavState::IDLE;
            servoCenter();
#if DEBUG_ENABLED
            Serial.println(F("[NAV] mode OFF -> IDLE motors STOP"));
#endif
            if (prev != RobotMode::OFF)
                queueEvt_("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"off\",\"on\":false,\"mode\":\"off\"}");
        } else if (m == RobotMode::AUTO) {
            motors_.ensureBegun();
            motors_.forceEnable();
            motors_.dumpDiag("robot_auto");
            st_ = NavState::DRIVE;
            motors_.forward();
#if DEBUG_ENABLED
            Serial.println(F("[NAV] mode AUTO -> DRIVE (prio: estop>cliff>US>cruise)"));
            Serial.println(F("[NAV] if wheels dead: EXT_PWR 4xAA + PWR jumper OFF + common GND"));
#endif
            queueEvt_("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"on\",\"on\":true,\"mode\":\"auto\"}");
        } else {
            motors_.ensureBegun();
            motors_.forceEnable();
            motors_.stop();
            st_ = NavState::IDLE;
            touchManual_();
#if DEBUG_ENABLED
            Serial.println(F("[NAV] mode MANUAL -> cmds drive; cliff e-stops unless mtest"));
#endif
            queueEvt_("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"manual\",\"on\":false,\"mode\":\"manual\"}");
        }
    }

    RobotMode mode() const { return mode_; }
    const char* modeStr() const {
        if (mode_ == RobotMode::AUTO) return "auto";
        if (mode_ == RobotMode::MANUAL) return "manual";
        return "off";
    }

    bool manualAction(const char* action, uint8_t speed, uint16_t ms) {
        if (!action) return false;
        if (mode_ != RobotMode::MANUAL) setMode(RobotMode::MANUAL);
        touchManual_();
        // MANUAL timed drive: full AFMotor PWM unless caller overrides speed.
        if (speed > 0) motors_.setSpeed(speed);
        else motors_.setSpeed(255);
        Buzzer::reclaimServoPin();
        // stop/scan/span: never gated by cliff (servo must always pulse SERVO_PIN).
        if (!strcmp(action, "stop")) {
            clearManualDriveIgnore_();
            motors_.stop();
            st_ = NavState::IDLE;
            manualUntil_ = 0;
            queueManualEvt_("stop", true);
            return true;
        }
        if (!strcmp(action, "scan")) {
            motors_.stop();
            lookAroundScan_("user");
            queueManualEvt_("scan", true);
            return true;
        }
        if (!strcmp(action, "span")) {
            forceIdlePan();
            queueManualEvt_("span", true);
            return true;
        }
        // Timed desk drive: ignore cliff for the burst so Telegram fwd works on desk (D23 HIGH).
        // AUTO mode still HOLDs on cliff - only MANUAL_MOVE uses benchIgnoreCliff_.
        uint16_t dur = ms;
        if (!strcmp(action, "fwd") || !strcmp(action, "back") ||
            !strcmp(action, "left") || !strcmp(action, "right")) {
            if (dur == 0) dur = (uint16_t)MANUAL_MOVE_MS_DEF;
            benchIgnoreCliff_ = true;
            motors_.ensureBegun();
            motors_.forceEnable();
            // Full PWM immediately - soft ramp from ~25 fails on desk TT motors.
            if (!strcmp(action, "fwd")) motors_.kickForward();
            else if (!strcmp(action, "back")) motors_.kickBackward();
            else if (!strcmp(action, "left")) motors_.kickTurnLeft();
            else motors_.kickTurnRight();
            st_ = NavState::MANUAL_MOVE;
            manualUntil_ = millis() + dur;
            lastManualKick_ = millis();
            strncpy(lastManualAction_, action, sizeof(lastManualAction_) - 1);
            lastManualAction_[sizeof(lastManualAction_) - 1] = 0;
#if DEBUG_ENABLED
            Serial.print(F("[NAV] MANUAL "));
            Serial.print(action);
            Serial.print(F(" ms="));
            Serial.print(dur);
            Serial.print(F(" cliffIgn=1 FULL kickPWM="));
            Serial.print(motors_.curPwm());
            Serial.print(F(" OCR1A="));
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
            Serial.print(OCR1A);
            Serial.print(F(" OCR3C="));
            Serial.print(OCR3C);
#else
            Serial.print(0);
            Serial.print(F(" OCR3C="));
            Serial.print(0);
#endif
            Serial.println(F(" ir/tcrt desk ok"));
#endif
            queueManualEvt_(action, true);
            logMotor_(action);
            return true;
        }
        queueManualEvt_(action ? action : "?", false);
        return false;
    }

    void setSpeed(uint8_t spd) { motors_.setSpeed(spd); touchManual_(); }
    void setBenchIgnoreCliff(bool v) { benchIgnoreCliff_ = v; }

    bool takeNavEvent(char* out, size_t n) {
        if (!evtPending_ || !out || n == 0) return false;
        strncpy(out, evtBuf_, n - 1);
        out[n - 1] = 0;
        evtPending_ = false;
        return true;
    }
    // Desk bench: spin M1/M2 ignoring cliff. Leaves robot OFF / IDLE / STOP.
    void motorBenchTest(uint16_t msEach = 700) {
        Serial.println(F("[NAV] MOTOR BENCH start (SAME kick path as fwd; cliff ignored)"));
        Serial.println(F("[NAV] wiring: EXT_PWR 4xAA, shield PWR jumper OFF, GND common, M1 left M2 right"));
        setMode(RobotMode::OFF);
        benchIgnoreCliff_ = true;
        st_ = NavState::IDLE;
        motors_.stop();
        motors_.setSpeed(255);
        motors_.forceEnable();
        Serial.println(F("[NAV] BENCH kickForward - watch OCR + wheels"));
        motors_.kickForward();
        logMotor_("bench_fwd");
        delay(msEach);
        Serial.println(F("[NAV] BENCH kickBackward"));
        motors_.kickBackward();
        logMotor_("bench_back");
        delay(msEach);
        motors_.stop();
        logMotor_("bench_stop");
        benchIgnoreCliff_ = false;
        setMode(RobotMode::OFF);
        st_ = NavState::IDLE;
        Serial.println(F("[NAV] MOTOR BENCH done - if OCR>=220 & OE=0 but no spin: EXT_PWR/AA/jumper/M1-M2"));
    }

    // Boot / health: brief kick, sample OCR, stop. Sets electrical pwm_ok (not EXT_PWR proof).
    bool proveMotorsPwm(uint16_t ms = 350) {
        Serial.println(F("[NAV] MOTOR PROVE kick - OCR must rise; wheels need EXT_PWR"));
        motors_.ensureBegun();
        motors_.setSpeed(MOTOR_SPEED_DEFAULT);
        motors_.forceEnable();
        benchIgnoreCliff_ = true;
        motors_.kickForward();
        delay(40);  // let timers settle
        bool ok = motors_.pwmRegistersOk(180);
        logMotor_("prove_fwd");
        Serial.print(F("[NAV] MOTOR PROVE OE="));
        Serial.print(motors_.oePin());
        Serial.print(F(" pwmOk="));
        Serial.println(ok ? 1 : 0);
        if (ms > 40) delay(ms - 40);
        motors_.stop();
        benchIgnoreCliff_ = false;
        logMotor_("prove_stop");
        if (ok) Serial.println(F("[NAV] MOTOR PROVE pwm_ok (MCU/AFMotor). If wheels dead: EXT_PWR 4xAA + jumper OFF"));
        else Serial.println(F("[NAV] MOTOR PROVE pwm_fail (OCR/OE) - software/timer path broken"));
        return ok;
    }

    // Force one idle FOV pan now (robot off / no chassis). User-visible.
    void forceIdlePan() {
        Serial.println(F("[NAV] FORCE idle pan - WATCH HORN on SER2/D10 now"));
        Serial.println(F("[NAV] wiring: SERVO VCC=MB102 5V, GND=common, signal=SER2/D10 (user plug)"));
        servoClaimPin(SERVO_PIN);
        lookAroundScan_("force");
        idleScanNext_ = millis() + SERVO_IDLE_SCAN_MS;
        Serial.println(F("[NAV] FORCE idle pan done"));
        Serial.println(F("[NAV] if horn STUCK: MB102/Arduino5V+GND+SER2/D10 (pulse_ok != motion)"));
    }

    bool enabled() const { return mode_ == RobotMode::AUTO; }
    bool isActive() const { return mode_ != RobotMode::OFF; }
    NavState state() const { return st_; }
    uint16_t distCm() const { return distC_; }
    // Logical look target degrees (0/90/180 labels), not continuous speed.
    uint8_t servoCmd() const { return servoCmd_; }
    uint8_t servoAngle() const { return servoCmd_; }
    char stateChar() const { static const char m[] = "IDSLCRXBlrEHM"; return m[(uint8_t)st_ < 13 ? (uint8_t)st_ : 0]; }
    uint16_t idlePing() { if (!enabled_) distC_ = pingCm(); return distC_; }

    void attachForNav() {
        servoClaimPin(SERVO_PIN);
        pulseUs_ = SERVO_US_STOP;
        servoCmd_ = SERVO_ANGLE_CENTER;
        idleScanNext_ = millis() + 2000UL;
#if SERVO_CONTINUOUS
#if SERVO_US_IDLE_SCAN
        Serial.println(F("[SERVO360] nav=bitbang-only SERVO_2/D10 burst+STOP. Idle US pan L/C/R ON."));
#else
        Serial.println(F("[SERVO360] nav=bitbang-only SERVO_2/D10 burst+STOP. Idle US pan OFF (span|scan). FOV max 270."));
#endif
#else
#if SERVO_US_IDLE_SCAN
        Serial.println(F("[SERVO180] nav=bitbang-only SERVO_2/D10. AFMotor deferred. Idle US pan L/C/R ON."));
#else
        Serial.println(F("[SERVO180] nav=bitbang-only SERVO_2/D10. Idle US pan OFF (span|scan)."));
#endif
#endif
    }

    void maintainPulses() { servoTick_(); }

    ChassisMotors& motors() { return motors_; }

    void loop() {
        servoTick_();
        motors_.tickRamp();

        if (mode_ == RobotMode::OFF) {
#if SERVO_US_IDLE_SCAN
            idleUsScanTick_();
#endif
            return;
        }

        uint32_t now = millis();

        // MANUAL: no auto-nav; cliff e-stops unless benchIgnoreCliff_ (timed desk drive / mtest).
        if (mode_ == RobotMode::MANUAL) {
            if (now - lastManualCmd_ >= MANUAL_TIMEOUT_MS) {
#if DEBUG_ENABLED
                Serial.println(F("[NAV] MANUAL timeout -> OFF"));
#endif
                setMode(RobotMode::OFF);
                return;
            }
            // Timed move end first so cliffIgn stays for the whole burst.
            if (st_ == NavState::MANUAL_MOVE && manualUntil_ != 0 &&
                (int32_t)(now - manualUntil_) >= 0) {
                motors_.stop();
                st_ = NavState::IDLE;
                manualUntil_ = 0;
                clearManualDriveIgnore_();
                lastManualAction_[0] = 0;
                logMotor_("MANUAL timed stop");
            } else if (st_ == NavState::MANUAL_MOVE && benchIgnoreCliff_ && lastManualAction_[0]) {
                if (now - lastManualKick_ >= 200UL) {
                    lastManualKick_ = now;
                    if (!strcmp(lastManualAction_, "fwd")) motors_.kickForward();
                    else if (!strcmp(lastManualAction_, "back")) motors_.kickBackward();
                    else if (!strcmp(lastManualAction_, "left")) motors_.kickTurnLeft();
                    else if (!strcmp(lastManualAction_, "right")) motors_.kickTurnRight();
                    if (!motors_.pwmRegistersOk(180)) logMotor_("MANUAL re-kick FAIL");
                }
            }
            // Desk/open-air: after ignore clears, stay IDLE - do NOT CLIFF_HOLD
            // or MQTT cliff evt (Telegram "Cliff hold" spam during MANUAL desk).
            if (!benchIgnoreCliff_ && cliffHit()) {
                if (st_ == NavState::MANUAL_MOVE) {
                    motors_.stop();
                    st_ = NavState::IDLE;
                    manualUntil_ = 0;
                    clearManualDriveIgnore_();
                    logMotor_("MANUAL cliff e-stop");
                } else if (st_ != NavState::IDLE) {
                    motors_.stop();
                    st_ = NavState::IDLE;
                }
                // no maybeCliffEvt_ in MANUAL
            }
            if (now - lastTick_ < NAV_TICK_MS) return;
            lastTick_ = now;
            return;
        }

        // AUTO: prio emergency > cliff (D23|D28) > US obstacle > cruise
        if (now - lastTick_ < NAV_TICK_MS) return;
        lastTick_ = now;

        if (cliffHit()) {
            const bool recovering =
                (st_ == NavState::CLIFF_REVERSE) ||
                (st_ == NavState::CLIFF_HOLD) ||
                (st_ == NavState::TURN_LEFT) ||
                (st_ == NavState::TURN_RIGHT) ||
                (st_ == NavState::REVERSE);
            if (!recovering) {
                bool tcrt = tcrtCliff_();
                bool irC = irCliff_();
                const bool cooled = (now - lastCliffAction_ >= CLIFF_RETRIGGER_MS);
                if (cooled) {
#if DEBUG_ENABLED
                    Serial.print(F("[NAV] CLIFF tcrt="));
                    Serial.print(tcrt ? 1 : 0);
                    Serial.print(F(" ir="));
                    Serial.print(irC ? 1 : 0);
                    Serial.println(F(" -> stop+reverse (prio over US)"));
#endif
                    motors_.stop();
                    motors_.backward();
                    st_ = NavState::CLIFF_REVERSE;
                    stateUntil_ = now + NAV_REVERSE_MS;
                    lastCliffAction_ = now;
                    logMotor_("BACK cliff");
                    maybeCliffEvt_();
                } else {
                    motors_.stop();
                    st_ = NavState::CLIFF_HOLD;
                    stateUntil_ = now + 200UL;
                    logMotor_("HOLD cliff (retrig)");
                }
            }
        } else if (st_ == NavState::CLIFF_HOLD) {
#if DEBUG_ENABLED
            Serial.println(F("[NAV] CLIFF clear -> DRIVE"));
#endif
            motors_.forward();
            st_ = NavState::DRIVE;
            logMotor_("FWD cliff clear");
        }

        switch (st_) {
        case NavState::IDLE:
            break;

        case NavState::DRIVE: {
            uint16_t d = pingCm();
            distC_ = d;
            if (d > 0 && d < US_OBSTACLE_CM) {
#if DEBUG_ENABLED
                Serial.print(F("[NAV] US obstacle cm="));
                Serial.print(d);
                Serial.println(F(" -> stop + lookAroundScan"));
#endif
                motors_.stop();
                sayObstacle();
                st_ = NavState::STOPPED;
                stateUntil_ = now + 80UL;
                logMotor_("STOP us");
                if (now - lastObsEvt_ >= OBS_MQTT_MIN_MS) {
                    lastObsEvt_ = now;
                    char b[80];
                    snprintf_P(b, sizeof(b),
                               PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"obstacle\",\"cm\":%u}"),
                               (unsigned)d);
                    queueEvt_(b);
                }
            }
            break;
        }

        case NavState::STOPPED:
            if ((int32_t)(now - stateUntil_) >= 0) {
                lookAroundScan_("scan");
                st_ = NavState::DECIDE;
                stateUntil_ = millis();
            }
            break;

        case NavState::SCAN_LEFT:
        case NavState::SCAN_RIGHT:
        case NavState::SCAN_CENTER:
            st_ = NavState::DECIDE;
            stateUntil_ = now;
            break;

        case NavState::DECIDE:
            if ((int32_t)(now - stateUntil_) < 0) break;
            if (distL_ == 0) distL_ = US_MAX_CM;
            if (distR_ == 0) distR_ = US_MAX_CM;
            if (distC_ == 0) distC_ = US_MAX_CM;
            {
                const uint16_t margin = 5;
                const bool lBlocked = distL_ < US_CLEAR_CM;
                const bool rBlocked = distR_ < US_CLEAR_CM;
                const bool cClear = distC_ >= US_CLEAR_CM;
#if DEBUG_ENABLED
                Serial.print(F("[NAV] DECIDE L=")); Serial.print(distL_);
                Serial.print(F(" C=")); Serial.print(distC_);
                Serial.print(F(" R=")); Serial.println(distR_);
#endif
                if (lBlocked && rBlocked) {
                    motors_.backward();
                    st_ = NavState::REVERSE;
                    stateUntil_ = now + NAV_REVERSE_MS;
                    logMotor_("BACK both");
                } else if (!lBlocked && !rBlocked && cClear &&
                           (uint16_t)abs((int)distL_ - (int)distR_) <= margin) {
                    motors_.forward();
                    st_ = NavState::DRIVE;
                    logMotor_("FWD clear");
                } else if (distL_ >= distR_ + margin || (!lBlocked && rBlocked)) {
                    motors_.turnLeft();
                    st_ = NavState::TURN_LEFT;
                    stateUntil_ = now + NAV_TURN_MS;
                    logMotor_("TURN_L");
                } else {
                    motors_.turnRight();
                    st_ = NavState::TURN_RIGHT;
                    stateUntil_ = now + NAV_TURN_MS;
                    logMotor_("TURN_R");
                }
            }
            break;

        case NavState::REVERSE:
            if ((int32_t)(now - stateUntil_) >= 0) {
                if (distL_ >= distR_) { motors_.turnLeft(); st_ = NavState::TURN_LEFT; }
                else { motors_.turnRight(); st_ = NavState::TURN_RIGHT; }
                stateUntil_ = now + NAV_TURN_MS;
            }
            break;

        case NavState::TURN_LEFT:
        case NavState::TURN_RIGHT:
            if ((int32_t)(now - stateUntil_) >= 0) {
                if (cliffTurnPending_ && cliffHit()) {
                    cliffTurnPending_ = false;
                    motors_.stop();
                    st_ = NavState::CLIFF_HOLD;
                    logMotor_("HOLD after cliff turn");
                } else {
                    cliffTurnPending_ = false;
                    motors_.forward();
                    st_ = NavState::DRIVE;
                    sayHappy();
                    logMotor_("FWD after turn");
                }
            }
            break;

        case NavState::CLIFF_REVERSE:
            if ((int32_t)(now - stateUntil_) >= 0) {
                motors_.turnLeft();
                st_ = NavState::TURN_LEFT;
                stateUntil_ = now + NAV_TURN_MS;
                cliffTurnPending_ = true;
                logMotor_("TURN_L after cliff");
            }
            break;

        case NavState::MANUAL_MOVE:
            if (manualUntil_ != 0 && (int32_t)(now - manualUntil_) >= 0) {
                motors_.stop();
                st_ = NavState::IDLE;
                manualUntil_ = 0;
                clearManualDriveIgnore_();
            }
            break;

        case NavState::CLIFF_HOLD:
            motors_.stop();
            break;
        }
    }


private:
    void emitBlocking_(uint16_t highUs, uint32_t phaseMs, const char* label) {
        servoClaimPin(SERVO_PIN);
        Serial.print(F("[PULSE] BEGIN pin=D"));
        Serial.print((int)SERVO_PIN);
        Serial.print(F(" highUs="));
        Serial.print(highUs);
        Serial.print(F(" phaseMs="));
        Serial.print(phaseMs);
        Serial.print(F(" label="));
        Serial.println(label);
        uint32_t start = millis();
        uint32_t frames = 0;
        while ((uint32_t)(millis() - start) < phaseMs) {
            servoPulseFrame(SERVO_PIN, highUs);
            frames++;
        }
        pulseUs_ = highUs;
        nextPulseUs_ = micros();
        Serial.print(F("[PULSE] END frames="));
        Serial.println(frames);
    }

#if SERVO_CONTINUOUS
    void burstThenStop_(uint16_t driveUs, uint32_t burstMs, uint8_t targetDeg, const char* label) {
        Serial.print(F("[SERVO] BURST targetDeg="));
        Serial.print(targetDeg);
        Serial.print(F(" driveUs="));
        Serial.print(driveUs);
        Serial.print(F(" burstMs="));
        Serial.print(burstMs);
        Serial.print(F(" ~"));
        Serial.print((int)SERVO_BURST_DEG);
        Serial.print(F("deg "));
        Serial.println(label);
        emitBlocking_(driveUs, burstMs, label);
        Serial.print(F("[SERVO] STOP 1500 after targetDeg="));
        Serial.println(targetDeg);
        emitBlocking_(SERVO_US_STOP, SERVO_STOP_MS, "STOP_1500");
        pulseUs_ = SERVO_US_STOP;
        servoCmd_ = targetDeg;
    }

    void lookAroundScan_(const char* tag) {
        Serial.print(F("[US_SCAN] "));
        Serial.print(tag);
        Serial.print(F(" burst pan continuous FOV~")); Serial.print((int)SERVO_LOOK_FOV_DEG); Serial.println(F(" (STOP after each)"));

        burstThenStop_(SERVO_US_CCW, SERVO_BURST_MS_LEFT, SERVO_ANGLE_LEFT, "L_~135deg");
        distL_ = pingCm();
        Serial.print(F("[US_SCAN] leftCm=")); Serial.print(distL_);
        Serial.print(F(" targetDeg=")); Serial.println(SERVO_ANGLE_LEFT);

        burstThenStop_(SERVO_US_CW, SERVO_BURST_MS_LEFT + SERVO_BURST_MS_RIGHT, SERVO_ANGLE_RIGHT, "R_~270travel");
        distR_ = pingCm();
        Serial.print(F("[US_SCAN] rightCm=")); Serial.print(distR_);
        Serial.print(F(" targetDeg=")); Serial.println(SERVO_ANGLE_RIGHT);

        burstThenStop_(SERVO_US_CCW, SERVO_BURST_MS_RIGHT, SERVO_ANGLE_CENTER, "C_return_~135deg");
        distC_ = pingCm();
        Serial.print(F("[US_SCAN] centerCm=")); Serial.print(distC_);
        Serial.print(F(" targetDeg=")); Serial.println(SERVO_ANGLE_CENTER);
        pulseUs_ = SERVO_US_STOP;
        servoCmd_ = SERVO_ANGLE_CENTER;
        if (tag && strcmp(tag, "idle") != 0) {
            char b[96];
            snprintf_P(b, sizeof(b),
                       PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"scan\",\"l\":%u,\"c\":%u,\"r\":%u}"),
                       (unsigned)distL_, (unsigned)distC_, (unsigned)distR_);
            queueEvt_(b);
        }
    }
#else
    void holdAnglePing_(uint8_t deg, const char* label) {
        uint16_t us = servoAngleToUs(deg);
        emitBlocking_(us, SERVO_HOLD_MS, label);
        servoCmd_ = deg;
        pulseUs_ = us;
    }

    void lookAroundScan_(const char* tag) {
        (void)tag;
        holdAnglePing_(SERVO_ANGLE_LEFT, "scan_L");
        distL_ = pingCm();
        Serial.print(F("[US_SCAN] leftCm=")); Serial.print(distL_);
        Serial.print(F(" angle=")); Serial.println(SERVO_ANGLE_LEFT);

        holdAnglePing_(SERVO_ANGLE_RIGHT, "scan_R");
        distR_ = pingCm();
        Serial.print(F("[US_SCAN] rightCm=")); Serial.print(distR_);
        Serial.print(F(" angle=")); Serial.println(SERVO_ANGLE_RIGHT);

        holdAnglePing_(SERVO_ANGLE_CENTER, "scan_C");
        distC_ = pingCm();
        Serial.print(F("[US_SCAN] centerCm=")); Serial.print(distC_);
        Serial.print(F(" angle=")); Serial.println(SERVO_ANGLE_CENTER);
    }
#endif

    void servoTick_() {
        servoReclaimTimer2();
        uint32_t now = micros();
        if ((int32_t)(now - nextPulseUs_) < 0) return;
        nextPulseUs_ = now + SERVO_FRAME_US;
        uint16_t us = pulseUs_;
#if SERVO_CONTINUOUS
        us = SERVO_US_STOP;
        pulseUs_ = SERVO_US_STOP;
#else
        if (us < SERVO_US_MIN) us = SERVO_US_MIN;
        if (us > SERVO_US_MAX) us = SERVO_US_MAX;
#endif
        digitalWrite(SERVO_PIN, HIGH);
        delayMicroseconds(us);
        digitalWrite(SERVO_PIN, LOW);
    }

#if SERVO_US_IDLE_SCAN
    void idleUsScanTick_() {
        uint32_t now = millis();
        if ((int32_t)(now - idleScanNext_) < 0) return;
#if SERVO_CONTINUOUS
        Serial.println(F("[US_SCAN] idle pan SERVO_2/D10 continuous burst+STOP (no chassis)"));
#else
        Serial.println(F("[US_SCAN] idle pan SERVO_2/D10 180 positional (no chassis)"));
#endif
        lookAroundScan_("idle");
        idleScanNext_ = millis() + SERVO_IDLE_SCAN_MS;
        Serial.print(F("[US_SCAN] idle pan done; next in "));
        Serial.print((unsigned long)SERVO_IDLE_SCAN_MS);
#if SERVO_CONTINUOUS
        Serial.println(F(" ms -- user: confirm horn pans ~270deg FOV (~135 L/R) then STOPs"));
#else
        Serial.println(F(" ms -- user: confirm horn pans L/C/R (not endless spin)"));
#endif
    }
#endif

    void servoCenter() {
        pulseUs_ = SERVO_US_STOP;
        servoCmd_ = SERVO_ANGLE_CENTER;
    }
    void servoStop() { servoCenter(); }
    void servoGoto(uint8_t deg) {
#if SERVO_CONTINUOUS
        (void)deg;
        pulseUs_ = SERVO_US_STOP;
        servoCmd_ = deg;
#else
        if (deg > 180) deg = 180;
        pulseUs_ = servoAngleToUs(deg);
        servoCmd_ = deg;
#endif
    }

    // TCRT D28 + HW-201 D23 (under chassis). Priority over US when true.
    // D23: LOW=ground present; cliff when no ground (see IR.h). Not a front bumper.
    bool tcrtCliff_() const {
        int v = digitalRead(CLIFF_PIN);
#if CLIFF_ACTIVE_LOW
        return v == LOW;
#else
        return v == HIGH;
#endif
    }
    bool irCliff_() const {
        if (!ir_ || !ir_->enabled()) return false;
        // Prefer undebounced raw for fast stop; matches IR_OBS_ACTIVE_LOW polarity.
        return ir_->rawCliff();
    }
    bool cliffHit() const {
        return tcrtCliff_() || irCliff_();
    }
    void touchManual_() { lastManualCmd_ = millis(); }
    void clearManualDriveIgnore_() {
        if (benchIgnoreCliff_) {
            benchIgnoreCliff_ = false;
#if DEBUG_ENABLED
            Serial.println(F("[NAV] MANUAL cliffIgn cleared"));
#endif
        }
    }
    void queueManualEvt_(const char* action, bool ok = true) {
        char b[112];
        snprintf_P(b, sizeof(b),
                   PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"manual\",\"action\":\"%s\",\"ok\":%s,\"mode\":\"manual\"}"),
                   action, ok ? "true" : "false");
        queueEvt_(b);
    }
    void maybeCliffEvt_() {
        // MANUAL desk drive must not Telegram "Cliff hold" (AUTO only).
        if (mode_ == RobotMode::MANUAL) return;
        uint32_t now = millis();
        if (now - lastCliffEvt_ < CLIFF_MQTT_MIN_MS) return;
        lastCliffEvt_ = now;
        char b[80];
        snprintf_P(b, sizeof(b),
                   PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"cliff\",\"tcrt\":%u,\"ir\":%u}"),
                   tcrtCliff_() ? 1u : 0u, irCliff_() ? 1u : 0u);
        queueEvt_(b);
    }

    void queueEvt_(const char* json) {
        strncpy(evtBuf_, json, sizeof(evtBuf_) - 1);
        evtBuf_[sizeof(evtBuf_) - 1] = 0;
        evtPending_ = true;
    }
    void logMotor_(const char* why) {
#if DEBUG_ENABLED
        Serial.print(F("[NAV] motors "));
        Serial.print(why);
        Serial.print(F(" st="));
        Serial.print(stateChar());
        Serial.print(F(" run="));
        Serial.print(motors_.running() ? 1 : 0);
        Serial.print(F(" pwm="));
        Serial.print(motors_.curPwm());
        Serial.print(F("/"));
        Serial.print(motors_.targetPwm());
#if defined(__AVR_ATmega1280__) || defined(__AVR_ATmega2560__)
        Serial.print(F(" OCR1A="));
        Serial.print(OCR1A);
        Serial.print(F(" OCR3C="));
        Serial.print(OCR3C);
#endif
        Serial.println();
#endif
    }

    uint16_t pingCm() {
        digitalWrite(US_TRIG_PIN, LOW);
        delayMicroseconds(2);
        digitalWrite(US_TRIG_PIN, HIGH);
        delayMicroseconds(10);
        digitalWrite(US_TRIG_PIN, LOW);
        unsigned long us = pulseIn(US_ECHO_PIN, HIGH, 30000UL);
        if (us == 0) return 0;
        uint16_t cm = (uint16_t)(us / 58UL);
        if (cm > US_MAX_CM) cm = US_MAX_CM;
        return cm;
    }

    void sayObstacle() {
        if (!voice_) return;
        uint32_t now = millis();
        if (now - lastPhrase_ < 1500UL) return;
        lastPhrase_ = now;
        voice_->obstacle();
    }
    void sayHappy() {
        if (!voice_) return;
        uint32_t now = millis();
        if (now - lastPhrase_ < 2000UL) return;
        lastPhrase_ = now;
        voice_->happy();
    }

    ChassisMotors motors_;
    IrProx*       ir_ = nullptr;
    VoicePlayer*  voice_ = nullptr;
    NavState      st_;
    RobotMode     mode_;
    bool          enabled_;
    bool          benchIgnoreCliff_ = false;
    uint16_t      distC_, distL_, distR_;
    uint32_t      stateUntil_, lastTick_, lastPhrase_;
    uint32_t      manualUntil_ = 0;
    uint32_t      lastManualCmd_ = 0;
    uint32_t      lastManualKick_ = 0;
    char          lastManualAction_[8] = {0};
    uint8_t       servoCmd_;
    uint16_t      pulseUs_;
    uint32_t      nextPulseUs_;
    uint32_t      idleScanNext_;
    uint32_t      lastCliffEvt_ = 0;
    uint32_t      lastCliffAction_ = 0;
    uint32_t      lastObsEvt_ = 0;
    bool          cliffTurnPending_ = false;
    char          evtBuf_[96];
    bool          evtPending_ = false;
};
