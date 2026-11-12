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
#include "DisplayRenderer.h"
#include "StateManager.h"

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
                 servoCmd_(SERVO_ANGLE_CENTER), idleScanNext_(0),
                 display_(nullptr), state_(nullptr), buzzer_(nullptr),
                 lastProblemEm_(Emotion::COUNT), lastProblemMs_(0) {}

    void begin(IrProx* ir, VoicePlayer* voice, DisplayRenderer* display = nullptr,
               StateManager* state = nullptr, Buzzer* buzzer = nullptr) {
        ir_ = ir;
        voice_ = voice;
        display_ = display;
        state_ = state;
        buzzer_ = buzzer;
        lastProblemEm_ = Emotion::COUNT;
        lastProblemMs_ = 0;
        ultrasonicInitPins();
        pinMode(CLIFF_PIN, INPUT_PULLUP);
        motors_.begin();
        servoClaimPin(SERVO_PIN);
        servoCmd_ = SERVO_ANGLE_CENTER;
        servoCenter(360);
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

    void reportProblem(Emotion em, const char* bubbleText, uint16_t secs = 3, bool force = false) {
        uint32_t now = millis();
        if (!force && em == lastProblemEm_ && (now - lastProblemMs_ < 1800UL)) {
            return;
        }
        lastProblemEm_ = em;
        lastProblemMs_ = now;
        if (display_) {
            display_->say(bubbleText, secs);
        }
        if (state_) {
            state_->applyEmotion(em, secs);
        }
        if (buzzer_) {
            buzzer_->chimeFor(em);
        }
    }

    void showNotice(Emotion em, const char* bubbleText, uint16_t secs = 2) {
        if (display_) {
            display_->say(bubbleText, secs);
        }
        if (state_) {
            state_->applyEmotion(em, secs);
        }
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
            servoCenter(300);
            reportProblem(Emotion::NEUTRAL, "ROBOT OFF|Motors stopped|Standby mode", 2);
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
            servoCenter(240); // align horn to FRONT before cruising
            irGroundSeenInAuto_ = !isHoleOrSpaceAtBottom();
            motors_.dumpDiag("robot_auto");
            if (isHoleOrSpaceAtBottom()) {
                motors_.stop();
                st_ = NavState::CLIFF_HOLD;
                reportProblem(Emotion::SURPRISED, "HOLE DETECTED!|Motors halted|Clear ground", 3);
#if DEBUG_ENABLED
                Serial.println(F("[NAV] mode AUTO -> CLIFF_HOLD (hole/space at bottom!)"));
#endif
                maybeCliffEvt_();
            } else {
                st_ = NavState::DRIVE;
                motors_.forward();
                reportProblem(Emotion::HAPPY, "AUTO MODE ON|Cruising FWD|Radar Active", 2);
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
            servoCenter(200);
            reportProblem(Emotion::NEUTRAL, "MANUAL MODE|Steer via cmd|fwd/back/turn", 2);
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
        const bool isHeadAction = (!strcmp(action, "center") || !strcmp(action, "front") ||
                                   !strcmp(action, "scan")   || !strcmp(action, "span"));
        if (!isHeadAction && mode_ != RobotMode::MANUAL) {
            setMode(RobotMode::MANUAL);
        }
        touchManual_();
        if (speed > 0) motors_.setSpeed(speed);
        Buzzer::reclaimServoPin();

        if (!strcmp(action, "stop")) {
            clearManualDriveIgnore_();
            motors_.stop();
            st_ = NavState::IDLE;
            manualUntil_ = 0;
            pendingManualMs_ = 0;
            lastManualAction_[0] = 0;
            servoCenter(200);
            reportProblem(Emotion::NEUTRAL, "MANUAL STOP|Motors idle", 2);
            queueManualEvt_("stop", true);
            return true;
        }
        if (!strcmp(action, "center") || !strcmp(action, "front")) {
            motors_.stop();
            manualUntil_ = 0;
            pendingManualMs_ = 0;
#if SERVO_CONTINUOUS
            if (servoCmd_ == SERVO_ANGLE_CENTER) {
                // Physical confirmation nudge when already at center:
                servoContRotate(SERVO_PIN, -20);
                settleMs_(40);
                servoContRotate(SERVO_PIN, 20);
            } else {
                moveToAngle_(SERVO_ANGLE_CENTER, "center");
            }
#else
            moveToAngle_(SERVO_ANGLE_CENTER, "center");
#endif
            if (display_) display_->say("SERVO CENTER|Front 90 deg", 2);
            queueManualEvt_("center", true);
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
                delay(30);
                motors_.setSpeed(MOTOR_SPEED_DEFAULT);
                motors_.kickBackward(); // Immediately back away from the hole
                delay(500);
                motors_.stop();
                st_ = NavState::IDLE;
                manualUntil_ = 0;
                pendingManualMs_ = 0;
                clearManualDriveIgnore_();
                reportProblem(Emotion::SURPRISED, "HOLE AT BOTTOM|Cannot go FWD|Backing away!", 3, true);
#if DEBUG_ENABLED
                Serial.println(F("[NAV] MANUAL fwd REJECTED: hole at bottom -> back away"));
#endif
                queueManualEvt_("fwd", false);
                maybeCliffEvt_();
                return false;
            }

            benchIgnoreCliff_ = (strcmp(action, "fwd") != 0); // protect forward, permit rescue reverse/turn
            motors_.ensureBegun();
            motors_.forceEnable();
            if (!strcmp(action, "fwd")) {
                motors_.kickForward();
                reportProblem(Emotion::HAPPY, "MANUAL DRIVE|Moving forward", 2);
            } else if (!strcmp(action, "back")) {
                motors_.kickBackward();
                reportProblem(Emotion::THINKING, "MANUAL REVERSE|Moving backward", 2);
            } else if (!strcmp(action, "left")) {
                motors_.kickTurnLeft();
                reportProblem(Emotion::HAPPY, "MANUAL TURN|Turning left", 2);
            } else {
                motors_.kickTurnRight();
                reportProblem(Emotion::HAPPY, "MANUAL TURN|Turning right", 2);
            }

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

    void servoCenter(uint16_t holdMs = 300) {
        servoClaimPin(SERVO_PIN);
        servoCmd_ = SERVO_ANGLE_CENTER;
        if (holdMs > 0) {
#if SERVO_CONTINUOUS
            emitPhase_(SERVO_CONT_US_STOP, holdMs, "center_stop");
#else
            emitPhase_(servoAngleToUs(SERVO_ANGLE_CENTER), holdMs, "center_front");
#endif
        }
        digitalWrite(SERVO_PIN, LOW);
    }

    void smoothMoveTo(uint8_t deg, const char* label = "manual_angle") {
        moveToAngle_(deg, label);
    }

    uint16_t testPulseUs(uint16_t highUs, uint32_t phaseMs = 500) {
        servoClaimPin(SERVO_PIN);
        uint16_t avg = 0;
        servoRunPhase(SERVO_PIN, highUs, phaseMs, &avg);
        servoClaimPin(SERVO_PIN);
        return avg;
    }

#if SERVO_CONTINUOUS
    // Calibration helper (USB desk `burst`): raw relative rotation that does NOT
    // update the dead-reckoned angle, so the horn can be re-aligned by hand.
    uint16_t testRotate(int16_t deg, uint16_t driveUs = SERVO_CONT_DRIVE_US) {
        return servoContRotate(SERVO_PIN, deg, driveUs);
    }

    uint16_t testBurst(bool isCcw, uint16_t deg, uint16_t driveUs = 0) {
        return testRotate(isCcw ? (int16_t)deg : -(int16_t)deg, driveUs ? driveUs : SERVO_CONT_DRIVE_US);
    }
#endif

    void attachForNav() {
        servoCenter(300);
        idleScanNext_ = millis() + SERVO_IDLE_SCAN_MS;
        Serial.print(F("[SERVO] nav attached on SERV_2 (D"));
        Serial.print((int)SERVO_PIN);
        Serial.println(SERVO_CONTINUOUS ? F(") mode=CONTINUOUS_SLOW_180") : F(") mode=180_POSITIONAL FRONT=90"));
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

    bool tcrtRawCliff() const { return tcrtRawCliff_(); }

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

#if MANUAL_TIMEOUT_MS > 0
            if (now - lastManualCmd_ >= MANUAL_TIMEOUT_MS) {
#if DEBUG_ENABLED
                Serial.println(F("[NAV] MANUAL timeout -> OFF"));
#endif
                setMode(RobotMode::OFF);
                return;
            }
#endif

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
                motors_.kickBackward();
                delay(400);
                motors_.stop();
                st_ = NavState::IDLE;
                manualUntil_ = 0;
                pendingManualMs_ = 0;
                clearManualDriveIgnore_();
                lastManualAction_[0] = 0;
                reportProblem(Emotion::SURPRISED, "HOLE DETECTED!|Stopping &|Backing away...", 3, true);
#if DEBUG_ENABLED
                Serial.println(F("[NAV] MANUAL fwd ABORTED: hole/space at bottom! Stopped & backed away."));
#endif
                maybeCliffEvt_();
                logMotor_("MANUAL fwd hole back");
            } else if (!benchIgnoreCliff_ && isHoleOrSpaceAtBottom()) {
                if (st_ != NavState::IDLE && !strcmp(lastManualAction_, "fwd")) {
                    motors_.stop();
                    st_ = NavState::IDLE;
                    manualUntil_ = 0;
                    clearManualDriveIgnore_();
                    reportProblem(Emotion::SURPRISED, "HOLE DETECTED!|Drop-off ahead|Motors stopped", 3, true);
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
                (st_ == NavState::TURN_LEFT) ||
                (st_ == NavState::TURN_RIGHT);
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
                    reportProblem(Emotion::SURPRISED, "HOLE DETECTED!|Stopping &|Backing away...", 3, true);
                    logMotor_("BACK cliff/hole");
                    maybeCliffEvt_();
                } else {
                    motors_.stop();
                    st_ = NavState::CLIFF_HOLD;
                    stateUntil_ = now + 200UL;
                    reportProblem(Emotion::SURPRISED, "EDGE DETECTED!|Drop-off ahead|Motors stopped", 3);
                    logMotor_("HOLD cliff (retrig)");
                }
            }
        } else if (st_ == NavState::CLIFF_HOLD) {
#if DEBUG_ENABLED
            Serial.println(F("[NAV] CLIFF/HOLE clear -> DRIVE"));
#endif
            motors_.forward();
            st_ = NavState::DRIVE;
            reportProblem(Emotion::HAPPY, "GROUND CLEAR!|Cruising FWD", 2);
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
                reportProblem(Emotion::THINKING, "OBSTACLE AHEAD|Scanning front|Deciding path", 2);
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
                const bool cClear = (distC_ >= US_CLEAR_CM);
                const bool lClear = (distL_ >= US_CLEAR_CM);
                const bool rClear = (distR_ >= US_CLEAR_CM);
#if DEBUG_ENABLED
                Serial.print(F("[NAV] DECIDE L=")); Serial.print(distL_);
                Serial.print(F(" C=")); Serial.print(distC_);
                Serial.print(F(" R=")); Serial.println(distR_);
#endif
                if (isHoleOrSpaceAtBottom()) {
                    motors_.stop();
                    st_ = NavState::CLIFF_HOLD;
                    reportProblem(Emotion::SURPRISED, "HOLE DETECTED!|Motors halted|Clear ground", 3);
                    logMotor_("HOLD hole in decide");
                    break;
                }

                if (cClear) {
                    // Path ahead is clear! Cruise forward.
                    motors_.forward();
                    st_ = NavState::DRIVE;
                    reportProblem(Emotion::HAPPY, "PATH IS CLEAR!|Cruising FWD", 2);
                    logMotor_("FWD clear");
                } else if (!lClear && !rClear) {
                    // Front and both sides obstructed: reverse away.
                    motors_.backward();
                    st_ = NavState::REVERSE;
                    stateUntil_ = now + NAV_REVERSE_MS;
                    reportProblem(Emotion::SAD, "ALL BLOCKED!|Backing away &|Turning round", 2);
                    logMotor_("BACK both");
                } else if (distL_ >= distR_) {
                    // Left has more room: steer left.
                    motors_.turnLeft();
                    st_ = NavState::TURN_LEFT;
                    stateUntil_ = now + NAV_TURN_MS;
                    reportProblem(Emotion::THINKING, "OBSTACLE FRONT|Steering left|Way is clear", 2);
                    logMotor_("TURN_L");
                } else {
                    // Right has more room: steer right.
                    motors_.turnRight();
                    st_ = NavState::TURN_RIGHT;
                    stateUntil_ = now + NAV_TURN_MS;
                    reportProblem(Emotion::THINKING, "OBSTACLE FRONT|Steering right|Way is clear", 2);
                    logMotor_("TURN_R");
                }
            }
            break;

        case NavState::REVERSE:
            if ((int32_t)(now - stateUntil_) >= 0) {
                if (distL_ >= distR_) {
                    motors_.turnLeft();
                    st_ = NavState::TURN_LEFT;
                    reportProblem(Emotion::THINKING, "TURNING LEFT|After reverse", 2);
                } else {
                    motors_.turnRight();
                    st_ = NavState::TURN_RIGHT;
                    reportProblem(Emotion::THINKING, "TURNING RIGHT|After reverse", 2);
                }
                stateUntil_ = now + NAV_TURN_MS;
            }
            break;

        case NavState::TURN_LEFT:
        case NavState::TURN_RIGHT:
            if ((int32_t)(now - stateUntil_) >= 0) {
                if (isHoleOrSpaceAtBottom()) {
                    cliffTurnPending_ = false;
                    motors_.stop();
                    st_ = NavState::CLIFF_HOLD;
                    reportProblem(Emotion::SURPRISED, "EDGE DETECTED!|Drop-off ahead|Motors stopped", 3);
                    logMotor_("HOLD after turn: hole present");
                } else {
                    cliffTurnPending_ = false;
                    motors_.forward();
                    st_ = NavState::DRIVE;
                    sayHappy();
                    reportProblem(Emotion::HAPPY, "CRUISING AHEAD|Path is clear", 2);
                    logMotor_("FWD after turn");
                }
            }
            break;

        case NavState::CLIFF_REVERSE:
            if ((int32_t)(now - stateUntil_) >= 0) {
                if (isHoleOrSpaceAtBottom()) {
                    if (cliffEscapeTries_ < 3) {
                        cliffEscapeTries_++;
                        motors_.backward();
                        stateUntil_ = now + NAV_REVERSE_MS;
                        reportProblem(Emotion::SURPRISED, "EDGE DETECTED!|Backing further|Away from edge", 3);
                        logMotor_("BACK cliff retry");
                    } else {
                        cliffEscapeTries_ = 0;
                        motors_.turnRight();
                        st_ = NavState::TURN_RIGHT;
                        stateUntil_ = now + (NAV_TURN_MS * 2);
                        reportProblem(Emotion::SURPRISED, "EDGE DETECTED!|Pivoting away|From drop-off", 3);
                        logMotor_("TURN_R cliff escape");
                    }
                } else {
                    cliffEscapeTries_ = 0;
                    motors_.turnLeft();
                    st_ = NavState::TURN_LEFT;
                    stateUntil_ = now + NAV_TURN_MS;
                    cliffTurnPending_ = true;
                    reportProblem(Emotion::THINKING, "TURNING AWAY|From edge...|Steering L", 2);
                    logMotor_("TURN_L after cliff");
                }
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
            if (!isHoleOrSpaceAtBottom()) {
                cliffEscapeTries_ = 0;
                if (mode_ == RobotMode::AUTO) {
                    st_ = NavState::DRIVE;
                    motors_.forward();
                    reportProblem(Emotion::HAPPY, "GROUND CLEAR!|Cruising FWD", 2);
                    logMotor_("FWD ground cleared");
                } else {
                    st_ = NavState::IDLE;
                }
            }
            break;
        }
    }

private:
    static void settleMs_(uint32_t ms) {
        uint32_t t0 = millis();
        while ((uint32_t)(millis() - t0) < ms) {
            kukuFeed();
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

    void smoothMoveAngle_(uint8_t targetDeg, const char* label, uint8_t stepDeg = SERVO_SWEEP_STEP_DEG) {
        if (targetDeg < SERVO_SAFE_MIN_DEG) targetDeg = SERVO_SAFE_MIN_DEG;
        if (targetDeg > SERVO_SAFE_MAX_DEG) targetDeg = SERVO_SAFE_MAX_DEG;

        int current = (int)servoCmd_;
        int target = (int)targetDeg;
        int8_t step = (target >= current) ? (int8_t)stepDeg : -(int8_t)stepDeg;

#if DEBUG_ENABLED
        Serial.print(F("[SERVO_SLOW] from=")); Serial.print(current);
        Serial.print(F(" to=")); Serial.print(target);
        Serial.print(F(" step=")); Serial.print((int)step);
        Serial.print(F(" label=")); Serial.println(label);
#endif
        servoClaimPin(SERVO_PIN);
        while (current != target) {
            current += step;
            if ((step > 0 && current > target) || (step < 0 && current < target)) {
                current = target;
            }
            servoPulseFrame(SERVO_PIN, servoAngleToUs((uint8_t)current));
#if defined(SERVO_STEP_DELAY_MS) && SERVO_STEP_DELAY_MS > 0
            settleMs_(SERVO_STEP_DELAY_MS);
#endif
        }
        // Emit 8 holding frames (160ms) at target angle to firmly settle
        for (uint8_t i = 0; i < 8; i++) {
            servoPulseFrame(SERVO_PIN, servoAngleToUs(targetDeg));
        }
        servoClaimPin(SERVO_PIN); // pull pin LOW so idle servo draws zero current
        servoCmd_ = targetDeg;
        if (SERVO_SETTLE_MS > 0) settleMs_(SERVO_SETTLE_MS);
    }

#if SERVO_CONTINUOUS
    // Continuous servo: dead-reckoned relative move from servoCmd_ to targetDeg
    // using the shared full-torque stepped crawl (ServoPulse.h).
    void moveToAngle_(uint8_t targetDeg, const char* label) {
        if (targetDeg < SERVO_SAFE_MIN_DEG) targetDeg = SERVO_SAFE_MIN_DEG;
        if (targetDeg > SERVO_SAFE_MAX_DEG) targetDeg = SERVO_SAFE_MAX_DEG;
        const int16_t delta = (int16_t)targetDeg - (int16_t)servoCmd_;
#if DEBUG_ENABLED
        Serial.print(F("[SERVO_STEP] from=")); Serial.print(servoCmd_);
        Serial.print(F(" to=")); Serial.print(targetDeg);
        Serial.print(F(" label=")); Serial.println(label);
#endif
        servoContRotate(SERVO_PIN, delta);
        servoCmd_ = targetDeg;
        settleMs_(SERVO_SETTLE_MS);
    }
#else
    void moveToAngle_(uint8_t targetDeg, const char* label) { smoothMoveAngle_(targetDeg, label); }
#endif

    // 180 deg front radar sweep, identical for both servo types:
    // Center (90) -> Right (0) -> Left (180) -> Center/FRONT (90), ping at each stop.
    void lookAroundScan_(const char* tag) {
        if (display_) {
            display_->say("RADAR SCAN|Slow 180 sweep|Checking path", 2);
        }
        servoClaimPin(SERVO_PIN);
        moveToAngle_(SERVO_ANGLE_RIGHT, "scan_R");
        distR_ = pingCm();
        moveToAngle_(SERVO_ANGLE_LEFT, "scan_L");
        distL_ = pingCm();
        moveToAngle_(SERVO_ANGLE_CENTER, "scan_front");
        distC_ = pingCm();
        finishScanLogAndEvt_(tag);
    }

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

    ChassisMotors    motors_;
    IrProx*          ir_ = nullptr;
    VoicePlayer*     voice_ = nullptr;
    DisplayRenderer* display_ = nullptr;
    StateManager*    state_ = nullptr;
    Buzzer*          buzzer_ = nullptr;
    Emotion          lastProblemEm_ = Emotion::COUNT;
    uint32_t         lastProblemMs_ = 0;
    NavState         st_;
    RobotMode        mode_;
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
    uint8_t       cliffEscapeTries_ = 0;
    char          evtBuf_[96];
    bool          evtPending_ = false;
};
