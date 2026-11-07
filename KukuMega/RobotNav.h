// =====================================================================
// RobotNav.h -- Autonomous obstacle/cliff navigation & manual drive
//
// Hardware:
//   - L293D Shield M1 (left, D11) & M2 (right, D3) via ChassisMotors (~1 kHz PWM)
//   - Shield SERV_2 (Mega D9 / PH6 / OC2B): 180 deg ultrasonic pan servo via ServoPulse.h
//   - HY-SRF05 ultrasonic (Trig D24, Echo D26) via Ultrasonic.h
//   - TCRT5000 cliff sensor (D28, active-LOW = cliff)
//   - HW-201 downward IR (D23, active-LOW = ground reflection) via IrProx
// =====================================================================
#pragma once

#include <Arduino.h>
#include "config.h"
#include "ServoPulse.h"
#include "Ultrasonic.h"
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
    CLIFF_HOLD,
    MANUAL_MOVE
};

enum class RobotMode : uint8_t { OFF = 0, AUTO = 1, MANUAL = 2 };

class RobotNav {
public:
    RobotNav() : st_(NavState::IDLE), mode_(RobotMode::OFF), enabled_(false),
                 distC_(0), distL_(0), distR_(0),
                 stateUntil_(0), lastTick_(0), lastPhrase_(0),
                 servoCmd_(SERVO_ANGLE_CENTER), idleScanNext_(0) {}

    void begin(IrProx* ir, VoicePlayer* voice) {
        ir_ = ir;
        voice_ = voice;
        ultrasonicInitPins();
        pinMode(CLIFF_PIN, INPUT_PULLUP);
        motors_.begin();
        servoClaimPin(SERVO_PIN);
        servoCmd_ = SERVO_ANGLE_CENTER;
        tcrtCliffCnt_ = 0;
        irGroundSeenInAuto_ = false;
#if ROBOT_AUTOSTART
        setMode(RobotMode::AUTO);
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
        if (m == mode_ && m == RobotMode::MANUAL) {
            touchManual_();
            return;
        }
        RobotMode prev = mode_;
        mode_ = m;
        enabled_ = (m == RobotMode::AUTO);
        benchIgnoreCliff_ = false;
        manualUntil_ = 0;
        pendingManualMs_ = 0;
        tcrtCliffCnt_ = 0;

        if (m == RobotMode::OFF) {
            motors_.stop();
            st_ = NavState::IDLE;
            servoCenter();
#if DEBUG_ENABLED
            Serial.println(F("[NAV] mode OFF -> IDLE motors STOP"));
#endif
            if (prev != RobotMode::OFF) {
                queueEvt_("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"off\",\"on\":false,\"mode\":\"off\"}");
            }
        } else if (m == RobotMode::AUTO) {
            motors_.ensureBegun();
            motors_.setSpeed(MOTOR_SPEED_DEFAULT);
            motors_.forceEnable();
            irGroundSeenInAuto_ = !isHoleOrSpaceAtBottom();
            motors_.dumpDiag("robot_auto");
            if (isHoleOrSpaceAtBottom()) {
                motors_.stop();
                st_ = NavState::CLIFF_HOLD;
#if DEBUG_ENABLED
                Serial.println(F("[NAV] mode AUTO -> CLIFF_HOLD (hole/space at bottom!)"));
#endif
                maybeCliffEvt_();
            } else {
                st_ = NavState::DRIVE;
                motors_.forward();
#if DEBUG_ENABLED
                Serial.print(F("[NAV] mode AUTO -> DRIVE irGroundArmed="));
                Serial.println(irGroundSeenInAuto_ ? 1 : 0);
#endif
            }
            queueEvt_("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"on\",\"on\":true,\"mode\":\"auto\"}");
        } else {
            motors_.ensureBegun();
            motors_.forceEnable();
            motors_.stop();
            st_ = NavState::IDLE;
            touchManual_();
#if DEBUG_ENABLED
            Serial.println(F("[NAV] mode MANUAL -> ready"));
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
        motors_.setSpeed(speed > 0 ? speed : 255);
        Buzzer::reclaimServoPin();

        if (!strcmp(action, "stop")) {
            clearManualDriveIgnore_();
            motors_.stop();
            st_ = NavState::IDLE;
            manualUntil_ = 0;
            pendingManualMs_ = 0;
            lastManualAction_[0] = 0;
            queueManualEvt_("stop", true);
            return true;
        }
        if (!strcmp(action, "scan")) {
            motors_.stop();
            manualUntil_ = 0;
            pendingManualMs_ = 0;
            lookAroundScan_("user");
            return true;
        }
        if (!strcmp(action, "span")) {
            motors_.stop();
            manualUntil_ = 0;
            pendingManualMs_ = 0;
            forceIdlePan();
            return true;
        }

        uint16_t dur = ms ? ms : (uint16_t)MANUAL_MOVE_MS_DEF;
        if (!strcmp(action, "fwd") || !strcmp(action, "back") ||
            !strcmp(action, "left") || !strcmp(action, "right")) {
            if (!strcmp(action, "fwd") && isHoleOrSpaceAtBottom()) {
                motors_.stop();
                st_ = NavState::IDLE;
                manualUntil_ = 0;
                pendingManualMs_ = 0;
                clearManualDriveIgnore_();
#if DEBUG_ENABLED
                Serial.println(F("[NAV] MANUAL fwd REJECTED: hole/space at bottom (IR detection LED OFF)"));
#endif
                queueManualEvt_("fwd", false);
                maybeCliffEvt_();
                return false;
            }

            benchIgnoreCliff_ = (strcmp(action, "fwd") != 0); // protect forward, permit rescue reverse/turn
            motors_.ensureBegun();
            motors_.forceEnable();
            if (!strcmp(action, "fwd")) motors_.kickForward();
            else if (!strcmp(action, "back")) motors_.kickBackward();
            else if (!strcmp(action, "left")) motors_.kickTurnLeft();
            else motors_.kickTurnRight();

            st_ = NavState::MANUAL_MOVE;
            manualKickMs_ = millis();
            pendingManualMs_ = dur; // latched in loop() after any blocking MQTT ACK publish
            manualUntil_ = 0;
            lastManualKick_ = manualKickMs_;
            strncpy(lastManualAction_, action, sizeof(lastManualAction_) - 1);
            lastManualAction_[sizeof(lastManualAction_) - 1] = 0;
#if DEBUG_ENABLED
            Serial.print(F("[NAV] MANUAL "));
            Serial.print(action);
            Serial.print(F(" reqMs="));
            Serial.print(dur);
            Serial.print(F(" pwm="));
            Serial.print(motors_.curPwm());
            Serial.print(F(" ocrL="));
            Serial.print(motors_.leftOcr());
            Serial.print(F(" ocrR="));
            Serial.println(motors_.rightOcr());
#endif
            queueManualEvt_(action, true);
            logMotor_(action);
            return true;
        }
        queueManualEvt_(action, false);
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

    void clearPendingEvt() { evtPending_ = false; }

    void motorBenchTest(uint16_t msEach = 900) {
        Serial.println(F("[NAV] MOTOR BENCH start (M1/M2 fwd -> back -> left -> right -> stop)"));
        setMode(RobotMode::OFF);
        benchIgnoreCliff_ = true;
        st_ = NavState::IDLE;
        motors_.stop();
        motors_.setSpeed(255);
        motors_.forceEnable();

        Serial.println(F("[NAV] BENCH kickForward"));
        motors_.kickForward();
        logMotor_("bench_fwd");
        delay(msEach);

        Serial.println(F("[NAV] BENCH kickBackward"));
        motors_.kickBackward();
        logMotor_("bench_back");
        delay(msEach);

        Serial.println(F("[NAV] BENCH kickTurnLeft"));
        motors_.kickTurnLeft();
        logMotor_("bench_left");
        delay(msEach / 2);

        Serial.println(F("[NAV] BENCH kickTurnRight"));
        motors_.kickTurnRight();
        logMotor_("bench_right");
        delay(msEach / 2);

        motors_.stop();
        motors_.setSpeed(MOTOR_SPEED_DEFAULT);
        logMotor_("bench_stop");
        benchIgnoreCliff_ = false;
        setMode(RobotMode::OFF);
        Serial.println(F("[NAV] MOTOR BENCH done"));
    }

    bool proveMotorsPwm(uint16_t ms = 300) {
        Serial.println(F("[NAV] MOTOR PROVE kick"));
        motors_.ensureBegun();
        motors_.setSpeed(MOTOR_SPEED_DEFAULT);
        motors_.forceEnable();
        benchIgnoreCliff_ = true;
        motors_.kickForward();
        delay(40);
        bool ok = motors_.pwmRegistersOk(MOTOR_MIN_PROVE_PWM);
        logMotor_("prove_fwd");
        Serial.print(F("[NAV] MOTOR PROVE OE="));
        Serial.print(motors_.oePin());
        Serial.print(F(" pwmOk="));
        Serial.println(ok ? 1 : 0);
        if (ms > 40) delay(ms - 40);
        motors_.stop();
        benchIgnoreCliff_ = false;
        logMotor_("prove_stop");
        return ok;
    }

    void forceIdlePan() {
        Serial.print(F("[NAV] FORCE servo pan on SERV_2 (D"));
        Serial.print((int)SERVO_PIN);
        Serial.println(F(")"));
        servoClaimPin(SERVO_PIN);
        lookAroundScan_("force");
        idleScanNext_ = millis() + SERVO_IDLE_SCAN_MS;
        Serial.println(F("[NAV] FORCE servo pan done"));
    }

    bool enabled() const { return mode_ == RobotMode::AUTO; }
    bool isActive() const { return mode_ != RobotMode::OFF; }
    NavState state() const { return st_; }
    uint16_t distCm() const { return distC_; }
    uint16_t leftCm() const { return distL_; }
    uint16_t centerCm() const { return distC_; }
    uint16_t rightCm() const { return distR_; }
    uint8_t servoCmd() const { return servoCmd_; }
    uint8_t servoAngle() const { return servoCmd_; }
    char stateChar() const { static const char m[] = "IDSLCRXBlrEHM"; return m[(uint8_t)st_ < 13 ? (uint8_t)st_ : 0]; }
    uint16_t idlePing() { if (!enabled_) distC_ = pingCm(); return distC_; }

    void attachForNav() {
        servoClaimPin(SERVO_PIN);
        servoCmd_ = SERVO_ANGLE_CENTER;
        idleScanNext_ = millis() + SERVO_IDLE_SCAN_MS;
        Serial.print(F("[SERVO] nav attached on SERV_2 (D"));
        Serial.print((int)SERVO_PIN);
        Serial.println(SERVO_CONTINUOUS ? F(") mode=CONTINUOUS") : F(") mode=180_POSITIONAL"));
    }

    void maintainPulses() { servoReclaimTimer2(); }

    ChassisMotors& motors() { return motors_; }

    // Instant check: true when either bottom IR sensor has lost ground reflection
    // (i.e. one LED is off = hole/space/drop-off) or TCRT cliff is active.
    // When true, the robot MUST stop moving forward.
    bool isHoleOrSpaceAtBottom() const {
        if (ir_ && ir_->enabled()) {
            if (ir_->rawCliff() || ir_->isCliff()) return true;
        }
        if (tcrtRawCliff_()) return true;
        return false;
    }

    void loop() {
        servoReclaimTimer2();
        motors_.tickRamp();

        if (mode_ == RobotMode::OFF) {
#if SERVO_US_IDLE_SCAN
            idleUsScanTick_();
#endif
            return;
        }

        uint32_t now = millis();

        if (mode_ == RobotMode::MANUAL) {
            // Latch manual move deadline AFTER any blocking AT+CIPSEND ACK publish
            // so ESP-01 TX latency never swallows the wheel drive window.
            if (st_ == NavState::MANUAL_MOVE && pendingManualMs_ > 0) {
                uint32_t elapsed = now - manualKickMs_;
                if (elapsed + 350UL < pendingManualMs_) {
                    manualUntil_ = manualKickMs_ + pendingManualMs_;
                } else {
                    // CIPSEND consumed most of a short burst: guarantee visible post-ACK roll
                    manualUntil_ = now + max((uint16_t)400, (uint16_t)(pendingManualMs_ / 2));
                }
                pendingManualMs_ = 0;
                touchManual_();
            }

            if (now - lastManualCmd_ >= MANUAL_TIMEOUT_MS) {
#if DEBUG_ENABLED
                Serial.println(F("[NAV] MANUAL timeout -> OFF"));
#endif
                setMode(RobotMode::OFF);
                return;
            }

            if (st_ == NavState::MANUAL_MOVE && manualUntil_ != 0 &&
                (int32_t)(now - manualUntil_) >= 0) {
                motors_.stop();
                st_ = NavState::IDLE;
                manualUntil_ = 0;
                clearManualDriveIgnore_();
                lastManualAction_[0] = 0;
                logMotor_("MANUAL timed stop");
            } else if (st_ == NavState::MANUAL_MOVE && benchIgnoreCliff_ && lastManualAction_[0]) {
                if (now - lastManualKick_ >= 250UL) {
                    lastManualKick_ = now;
                    motors_.rearmPwm();
                }
            }

            if (st_ == NavState::MANUAL_MOVE && !strcmp(lastManualAction_, "fwd") && isHoleOrSpaceAtBottom()) {
                motors_.stop();
                st_ = NavState::IDLE;
                manualUntil_ = 0;
                pendingManualMs_ = 0;
                clearManualDriveIgnore_();
                lastManualAction_[0] = 0;
#if DEBUG_ENABLED
                Serial.println(F("[NAV] MANUAL fwd ABORTED: hole/space at bottom! Motors STOP."));
#endif
                maybeCliffEvt_();
                logMotor_("MANUAL fwd hole stop");
            } else if (!benchIgnoreCliff_ && isHoleOrSpaceAtBottom()) {
                if (st_ != NavState::IDLE) {
                    motors_.stop();
                    st_ = NavState::IDLE;
                    manualUntil_ = 0;
                    clearManualDriveIgnore_();
                    logMotor_("MANUAL cliff e-stop");
                }
            }
            if (now - lastTick_ < NAV_TICK_MS) return;
            lastTick_ = now;
            return;
        }

        // AUTO mode: priority stack = emergency > hole/cliff > ultrasonic obstacle > cruise
        if (now - lastTick_ < NAV_TICK_MS) return;
        lastTick_ = now;

        if (isHoleOrSpaceAtBottom()) {
            const bool recovering =
                (st_ == NavState::CLIFF_REVERSE) ||
                (st_ == NavState::CLIFF_HOLD) ||
                (st_ == NavState::TURN_LEFT) ||
                (st_ == NavState::TURN_RIGHT) ||
                (st_ == NavState::REVERSE);
            if (!recovering) {
                const bool cooled = (now - lastCliffAction_ >= CLIFF_RETRIGGER_MS);
                if (cooled) {
#if DEBUG_ENABLED
                    Serial.println(F("[NAV] CLIFF/HOLE -> stop+reverse"));
#endif
                    motors_.stop();
                    motors_.backward();
                    st_ = NavState::CLIFF_REVERSE;
                    stateUntil_ = now + NAV_REVERSE_MS;
                    lastCliffAction_ = now;
                    logMotor_("BACK cliff/hole");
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
            Serial.println(F("[NAV] CLIFF/HOLE clear -> DRIVE"));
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
                    if (isHoleOrSpaceAtBottom()) {
                        motors_.stop();
                        st_ = NavState::CLIFF_HOLD;
                        logMotor_("HOLD hole in decide");
                    } else {
                        motors_.forward();
                        st_ = NavState::DRIVE;
                        logMotor_("FWD clear");
                    }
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
                if (cliffTurnPending_ || isHoleOrSpaceAtBottom()) {
                    cliffTurnPending_ = false;
                    motors_.stop();
                    st_ = NavState::CLIFF_HOLD;
                    logMotor_("HOLD after turn: hole present");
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
    static void settleMs_(uint32_t ms) {
        uint32_t t0 = millis();
        while ((uint32_t)(millis() - t0) < ms) {
            SERVO_IDLE_HOOK();
        }
    }

    void emitPhase_(uint16_t highUs, uint32_t phaseMs, const char* label) {
        Serial.print(F("[PULSE] BEGIN pin=D"));
        Serial.print((int)SERVO_PIN);
        Serial.print(F(" highUs="));
        Serial.print(highUs);
        Serial.print(F(" phaseMs="));
        Serial.print(phaseMs);
        Serial.print(F(" label="));
        Serial.println(label);
        uint16_t frames = servoRunPhase(SERVO_PIN, highUs, phaseMs);
        Serial.print(F("[PULSE] END frames="));
        Serial.println(frames);
    }

#if SERVO_CONTINUOUS
    void burstThenStop_(uint16_t driveUs, uint32_t burstMs, uint8_t targetDeg, const char* label) {
        emitPhase_(driveUs, burstMs, label);
        emitPhase_(SERVO_US_STOP, SERVO_STOP_MS, "STOP_1500");
        servoCmd_ = targetDeg;
    }

    void lookAroundScan_(const char* tag) {
        burstThenStop_(SERVO_US_CCW, SERVO_BURST_MS_LEFT, SERVO_ANGLE_LEFT, "scan_L");
        settleMs_(SERVO_SETTLE_MS);
        distL_ = pingCm();

        burstThenStop_(SERVO_US_CW, SERVO_BURST_MS_LEFT + SERVO_BURST_MS_RIGHT, SERVO_ANGLE_RIGHT, "scan_R");
        settleMs_(SERVO_SETTLE_MS);
        distR_ = pingCm();

        burstThenStop_(SERVO_US_CCW, SERVO_BURST_MS_RIGHT, SERVO_ANGLE_CENTER, "scan_C");
        settleMs_(SERVO_SETTLE_MS);
        distC_ = pingCm();

        finishScanLogAndEvt_(tag);
    }
#else
    void moveAngleAndSettle_(uint8_t deg, const char* label) {
        emitPhase_(servoAngleToUs(deg), SERVO_HOLD_MS, label);
        servoCmd_ = deg;
        if (SERVO_SETTLE_MS > 0) settleMs_(SERVO_SETTLE_MS);
    }

    void lookAroundScan_(const char* tag) {
        moveAngleAndSettle_(SERVO_ANGLE_LEFT, "scan_L");
        distL_ = pingCm();

        moveAngleAndSettle_(SERVO_ANGLE_RIGHT, "scan_R");
        distR_ = pingCm();

        moveAngleAndSettle_(SERVO_ANGLE_CENTER, "scan_C");
        distC_ = pingCm();

        finishScanLogAndEvt_(tag);
    }
#endif

    void finishScanLogAndEvt_(const char* tag) {
        Serial.print(F("[US_SCAN] tag="));
        Serial.print(tag ? tag : "?");
        Serial.print(F(" leftCm="));
        Serial.print(distL_);
        Serial.print(F(" centerCm="));
        Serial.print(distC_);
        Serial.print(F(" rightCm="));
        Serial.println(distR_);
        if (tag && strcmp(tag, "idle") != 0) {
            char b[96];
            snprintf_P(b, sizeof(b),
                       PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"scan\",\"l\":%u,\"c\":%u,\"r\":%u}"),
                       (unsigned)distL_, (unsigned)distC_, (unsigned)distR_);
            queueEvt_(b);
        }
    }

#if SERVO_US_IDLE_SCAN
    void idleUsScanTick_() {
        uint32_t now = millis();
        if ((int32_t)(now - idleScanNext_) < 0) return;
        lookAroundScan_("idle");
        idleScanNext_ = millis() + SERVO_IDLE_SCAN_MS;
    }
#endif

    void servoCenter() {
        servoClaimPin(SERVO_PIN);
        servoCmd_ = SERVO_ANGLE_CENTER;
    }

    bool tcrtRawCliff_() const {
        int v = digitalRead(CLIFF_PIN);
#if CLIFF_ACTIVE_LOW
        return v == LOW;
#else
        return v == HIGH;
#endif
    }

    bool irCliff_() const {
        if (!ir_ || !ir_->enabled()) return false;
        return ir_->rawCliff() || ir_->isCliff();
    }

    bool cliffHit_() const {
        return isHoleOrSpaceAtBottom();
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
        char b[96];
        snprintf_P(b, sizeof(b),
                   PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"manual\",\"action\":\"%s\",\"ok\":%s,\"mode\":\"manual\"}"),
                   action, ok ? "true" : "false");
        queueEvt_(b);
    }

    void maybeCliffEvt_() {
        uint32_t now = millis();
        if (now - lastCliffEvt_ < CLIFF_MQTT_MIN_MS) return;
        lastCliffEvt_ = now;
        char b[96];
        snprintf_P(b, sizeof(b),
                   PSTR("{\"v\":1,\"cmd\":\"robot\",\"evt\":\"cliff\",\"hole\":1,\"ir\":%u,\"tcrt\":%u}"),
                   (ir_ && (ir_->rawCliff() || ir_->isCliff())) ? 1u : 0u,
                   tcrtRawCliff_() ? 1u : 0u);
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
        Serial.print(F(" ocrL="));
        Serial.print(motors_.leftOcr());
        Serial.print(F(" ocrR="));
        Serial.println(motors_.rightOcr());
#endif
    }

    uint16_t pingCm() {
        return ultrasonicPingCm(1);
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
    bool          irGroundSeenInAuto_ = false;
    uint8_t       tcrtCliffCnt_ = 0;
    uint16_t      distC_, distL_, distR_;
    uint32_t      stateUntil_, lastTick_, lastPhrase_;
    uint32_t      manualKickMs_ = 0;
    uint16_t      pendingManualMs_ = 0;
    uint32_t      manualUntil_ = 0;
    uint32_t      lastManualCmd_ = 0;
    uint32_t      lastManualKick_ = 0;
    char          lastManualAction_[8] = {0};
    uint8_t       servoCmd_;
    uint32_t      idleScanNext_;
    uint32_t      lastCliffEvt_ = 0;
    uint32_t      lastCliffAction_ = 0;
    uint32_t      lastObsEvt_ = 0;
    bool          cliffTurnPending_ = false;
    char          evtBuf_[96];
    bool          evtPending_ = false;
};
