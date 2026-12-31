// =====================================================================
// config.h  --  Kuku Mega Wi-Fi Emotion Display + Robot chassis
// Non-secret hardware and application configuration.
// Edit values here. Do NOT put credentials here.
//
// Authoritative pin map (robot wiring):
//   L293D Motor Shield v1 stacked on Mega -- uses D3,D4,D5,D6,D7,D8,D11,D12.
//   Two TT DC motors on M1 (left, D11/OC1A) & M2 (right, D3/OC3C) via AFMotor (~1 kHz PWM).
//   Power motors from EXT_PWR (4xAA) or shield supply; common GND with Mega.
//   Shield servo headers (note inverted PCB silkscreen vs AVR pins):
//     SER1   (SERVO_1) -> Mega D10 (PB4 / Timer2 OC2A)
//     SERV_2 (SERVO_2) -> Mega D9  (PH6 / Timer2 OC2B) -- US pan 180 deg servo
//   HY-SRF05: Trig D24, Echo D26; OUT unused.
//   TCRT5000 cliff (digital D0): -> D28.
//   IR ground/cliff HW-201 OUT: -> D23 (faces DOWN; LOW=ground, HIGH=cliff; not front bumper).
//   DFPlayer Mini: REMOVED (VOICE_ENABLED 0). Serial3 D14/D15 free.
//   Buzzer: ENABLED on D22 via tone()/Buzzer.h (NPN driver; not D8 - shield owns D8).
//   Nokia 5110: RST30 CE31 DC32 DIN33 CLK34 (moved off D22-D26 for US/IR).
//   ESP-01: Serial2 D16/D17 -- do not break.
//   NRF24L01: DISABLED (SCANNER_ENABLED 0).
// =====================================================================

#pragma once

// --- Debug -----------------------------------------------------------
// Set to 1 to enable verbose Serial debug output (USB serial must be open).
// Set to 0 for production/standalone operation.
#define DEBUG_ENABLED  1

// --- Serial Ports ----------------------------------------------------
#define PC_BAUD    115200   // USB debug serial (Serial)
#define ESP_BAUD   115200   // ESP-01 hardware serial (Serial2 = pins 16/17)
#define DF_BAUD    9600     // DFPlayer Mini on Serial3 (D14 TX3 / D15 RX3)

// --- LCD Pin Assignments (Nokia 5110 / PCD8544) ----------------------
// Constructor order: Adafruit_PCD8544(CLK, DIN, DC, CE, RST)
// Moved to D30-D34 (PORTC) so D22-D28 are free for buzzer/IR/US/cliff.
#define LCD_CLK    34
#define LCD_DIN    33
#define LCD_DC     32
#define LCD_CE     31
#define LCD_RST    30

// LCD contrast (45-65 typical, adjust if display is too dark or blank)
#define LCD_CONTRAST  55

// --- IR ground/cliff (HW-201 digital OUT on D23, faces down) ---------
// Replaces the old VS1838B+LED proximity pair (D11/D2) which conflicted
// with the L293D shield. IR.h is now a thin digital wrapper; MQTT "ir"
// commands still work (sens/test are no-ops / stubs).
#define IR_ENABLED           1
#define IR_DEFAULT_ON        1
#define IR_DEFAULT_SENS      2       // kept for EEPROM / MQTT compat
#define IR_DEFAULT_REACT     0       // ground/cliff: never HAPPY-laugh on floor reflection
#define IR_REACT_COOLDOWN_MS 20000UL
#define IR_EVENT_MIN_MS      30000UL // desk cliff: less ground_ir MQTT spam
// HW-201 under chassis: LOW = ground reflection present; HIGH/open = no ground = CLIFF.
// NOT a front bumper. Nav uses isCliff(); LCD must not treat floor as proximity laugh.
#define IR_OBS_PIN           23
#define IR_OBS_ACTIVE_LOW    1       // 1: digital LOW means ground seen (reflection)

// --- Robot chassis / navigation --------------------------------------
#define ROBOT_ENABLED          1
#define ROBOT_AUTOSTART        0       // 0=boot IDLE (USB desk); 1=drive immediately
// L293D shield DC motor channel assignment (1..4) and lead polarity (1 or -1)
#define MOTOR_LEFT_CH          1       // Shield M1 = Mega D11 (PB5 / Timer1 OC1A)
#define MOTOR_RIGHT_CH         2       // Shield M2 = Mega D3  (PE5 / Timer3 OC3C)
#define MOTOR_LEFT_POLARITY    1       // set -1 if left wheel spins backward on fwd
#define MOTOR_RIGHT_POLARITY   1       // set -1 if right wheel spins backward on fwd
#define MOTOR_SPEED_DEFAULT  255       // 0..255: full PWM for maximum motor torque
#define MOTOR_SPEED_TURN     255       // full PWM to overcome differential turn friction
#define MOTOR_PWM_PRESCALER_256 1      // 1=244 Hz Fast PWM (prescaler 256): maximizes DC gearmotor torque & breaks stiction
#define MOTOR_MIN_PROVE_PWM  200       // minimum OCR value expected during self-test prove
#define MOTOR_RAMP_MS         40       // snappy ramp-up for immediate torque
#define MOTOR_RAMP_STEP      128       // PWM steps per ramp tick (full power in ~40ms)
#define MANUAL_TIMEOUT_MS    0UL       // manual mode auto-off timeout (0 = disabled, persists until explicit mode command)
#define MANUAL_MOVE_MS_DEF   1800UL    // default timed manual burst (post-ACK compensated)
#define OBS_MQTT_MIN_MS      60000UL   // obstacle MQTT evt at most 1/min

// L293D Motor Shield v1 servo headers:
//   SER1   (SERVO_1) -> Mega D10 (PB4 / Timer2 OC2A)
//   SERV_2 (SERVO_2) -> Mega D9  (PH6 / Timer2 OC2B)
#define SHIELD_SERVO_1_PIN    10
#define SHIELD_SERVO_2_PIN     9
#define SERVO_PIN             SHIELD_SERVO_2_PIN

// --- Ultrasonic Pan Servo (SERV_2 on Mega D9 / PH6 / Timer2 OC2B) ---
// Servo mode:
//   1 = Continuous rotation 360 servo (e.g. SG90-360 / MG90S-360):
//       - SERVO_CONT_US_STOP = STOP (0 RPM neutral)
//       - Full-torque STEPPED crawl: each step = short drive kick at
//         STOP +/- SERVO_CONT_DRIVE_US, then STOP frames (active brake).
//         Torque stays at maximum (lifts the HY-SRF05 on the horn) while the
//         average speed stays slow. A weak constant pulse (e.g. 1250/1750 us)
//         sits in this servo's dead/stall band once the sensor is mounted.
//       - Angles are dead-reckoned in degrees (same SERVO_ANGLE_* as mode 0):
//         Center -> Right -> Left -> Center, never past the 0..180 limits.
//   0 = Positional 180 servo (standard SG90 / MG90S 180 with internal potentiometer):
//       - 544 us = 0°, 1500 us = 90°, 2400 us = 180°
//       - 1 deg microstepping with delay for slow glide
#define SERVO_CONTINUOUS         1
#define SERVO_180                (!SERVO_CONTINUOUS)

// Continuous mode continuous drive constants (active when SERVO_CONTINUOUS == 1).
// SG90/MG90S 360 continuous servo:
//   - 1500 us = STOP (neutral, active electrical brake)
//   - 350 us drive offset: 1150 us CW / 1850 us CCW for slower, controlled spin
//   - Calibrated 2 ms/deg drive (~90 ms for 45°, ~180 ms for 90°)
//   - Active brake (80 ms at 1500 us) to stop rotation dead at target without overshoot
#define SERVO_CONT_US_STOP          1500  // neutral trim (adjust if horn creeps at rest)
#define SERVO_CONT_DRIVE_US          350  // drive offset: 1150 us CW / 1850 us CCW (gentle, controlled speed)
#define SERVO_CONT_MS_PER_DEG        2UL  // ms continuous drive per degree of rotation
#define SERVO_CONT_MIN_BURST_MS     80UL  // minimum drive burst to overcome stiction
#define SERVO_CONT_BRAKE_MS         80UL  // active brake duration (1500 us) to stop horn cleanly

// Positional mode constants (active when SERVO_CONTINUOUS == 0):
#define SERVO_US_MIN           544     // 0 deg full right (standard Arduino Servo MIN_PULSE_WIDTH)
#define SERVO_US_MID          1500     // 90 deg center front
#define SERVO_US_MAX          2400     // 180 deg full left (standard Arduino Servo MAX_PULSE_WIDTH)
#define SERVO_US_CW           SERVO_US_MIN
#define SERVO_US_CCW          SERVO_US_MAX
#define SERVO_US_STOP         SERVO_US_MID

// Front 180° radar sweep boundaries (0° to 180°, centered at 90° FRONT):
// Sweeps across the front hemisphere (0° Right -> 180° Left -> 90° Front).
#define SERVO_SAFE_MIN_DEG       0     // full right limit (0 deg)
#define SERVO_SAFE_MAX_DEG     180     // full left limit (180 deg)
#define SERVO_ANGLE_RIGHT        0     // full right scan angle (0 deg)
#define SERVO_ANGLE_CENTER      90     // FRONT position (straight ahead, 90 deg)
#define SERVO_ANGLE_LEFT       180     // full left scan angle (180 deg)
#define SERVO_HOLD_MS          300UL   // 50 Hz pulse train duration to reach angle firmly
#define SERVO_SETTLE_MS         80UL   // post-move settle before ultrasonic ping
#define SERVO_SWEEP_STEP_DEG     1     // 1 deg per step for ultra-smooth glide
#define SERVO_STEP_DELAY_MS      0UL   // 0ms delay: maintain 50 Hz frame timing without frame starvation
// Optional periodic idle scan / boot full sweep (0 = quiet center-only on boot)
#define SERVO_US_IDLE_SCAN       0
#define SERVO_BOOT_FORCE_PAN     0
#define SERVO_BOOT_FOV_PAN       0
#define SERVO_IDLE_SCAN_MS       10000UL
#define US_TRIG_PIN         24
#define US_ECHO_PIN         26
#define US_MAX_CM           200
#define US_OBSTACLE_CM      28      // stop / scan if closer than 28 cm (safe cushion to prevent collision)
#define US_CLEAR_CM         35      // clear path threshold (>= 35 cm)
#define CLIFF_PIN           28      // TCRT5000 digital D0
#define CLIFF_ACTIVE_LOW    1       // LOW = no reflection = edge/cliff
#define NAV_TICK_MS         50UL
#define NAV_REVERSE_MS      850UL   // sufficient reverse burst to pull IR away from hole
#define NAV_TURN_MS         600UL
// Cliff debounce: continuous protection (re-trigger immediately on new hole).
#define CLIFF_MQTT_MIN_MS      60000UL  // MQTT cliff evt at most 1/min
#define CLIFF_RETRIGGER_MS     1000UL   // min gap between cliff reverse entries
#define CLIFF_HOLD_AFTER       0        // 0=allow rescue turn/escape after reverse

#define VOICE_ENABLED       0   // DFPlayer removed (schematic v3); use buzzer
// DFPlayer SD layout (folder 01, tracks 001..):
//   01/001.mp3  boot / hello
//   01/002.mp3  obstacle ahead
//   01/003.mp3  edge / cliff
//   01/004.mp3  happy / clear
#define VOICE_TRACK_BOOT       1
#define VOICE_TRACK_OBSTACLE   2
#define VOICE_TRACK_EDGE       3
#define VOICE_TRACK_HAPPY      4
#define VOICE_VOLUME           22   // 0..30

// --- MQTT Topics -----------------------------------------------------
// All topics are generated from DEVICE_ID at runtime (see WiFiMqttManager.h).
// Prefix only -- device ID is appended in code.
#define MQTT_TOPIC_PREFIX  "kuku"
// Resulting topics:
//   kuku/<DEVICE_ID>/command    -- subscribe (QoS 0, bounded <=224 B JSON commands)
//   kuku/<DEVICE_ID>/status     -- publish retained (online / LWT offline)
//   kuku/<DEVICE_ID>/event      -- publish non-retained (ACKs, alerts, nav/scan events)
//   kuku/<DEVICE_ID>/telemetry  -- publish retained (periodic temp/light/IR snapshot)
//   kuku/<DEVICE_ID>/health     -- publish retained ready/reconnected + heartbeats/modules

// --- MQTT Settings ---------------------------------------------------
// PubSubClient packet buffer -- must fit the largest incoming or outgoing payload.
// Max command payload = 224 bytes; telemetry/health report ~260 bytes + MQTT framing.
#define MQTT_PACKET_SIZE   384

// MQTT keepalive interval in seconds.
#define MQTT_KEEPALIVE_S   30

// --- Wi-Fi / MQTT Reconnection ---------------------------------------
// Initial reconnect backoff in milliseconds.
#define RECONNECT_BASE_MS      2000UL
// Maximum reconnect backoff in milliseconds (cap at 60 s).
#define RECONNECT_MAX_MS      60000UL
// After this many milliseconds without MQTT, switch display to OFFLINE.
#define OFFLINE_DISPLAY_DELAY_MS  60000UL

// --- Command Validation ----------------------------------------------
// Maximum accepted payload size in bytes (reject larger).
#define CMD_MAX_BYTES    224
// Supported protocol version.
#define CMD_VERSION      1

// --- TTL -------------------------------------------------------------
// If a command includes "ttl" (seconds), revert to neutral after expiry.
// 0 means no TTL.
#define TTL_NONE   0

// --- Sensors / Buzzer ------------------------------------------------
#define LM35_PIN          A0       // LM35 Vout (5V supply), INTERNAL1V1 ref
#define LM35_VREF_MV      1100.0f  // Nominal AVR INTERNAL1V1 bandgap (mV)
#define LM35_ADC_STEPS    1024.0f  // AVR 10-bit ADC steps (ATmega1280 datasheet 26.7)
#define TEMP_CAL_DECI_DEFAULT 0    // Default calibration offset in 0.1 C (EEPROM persisted)
#define TEMP_CAL_DECI_MIN    -250  // -25.0 C min calibration offset
#define TEMP_CAL_DECI_MAX     250  // +25.0 C max calibration offset
#define BUZZER_PIN        22       // passive buzzer via tone() / Buzzer.h (schematic v3)
#define BUZZER_ENABLED    1        // 1 = Buzzer.h on D22 (DFPlayer removed)
#define CHIME_ON_FACE     1        // face-change chimes via Buzzer.h
#define SHOW_TEMP_ON_LCD  1        // small temp readout top-left of the LCD
#define SENSOR_SAMPLE_MS  2500UL   // LM35 sampling interval
#define TELEMETRY_INTERVAL_MS 5000UL  // periodic telemetry publish (live sync with Cloudflare)
#define TEMP_ALERT_C      35.0     // default alert threshold (runtime: cmd "alert")
#define TEMP_ALERT_HYST_C 1.0      // re-arm when below TEMP_ALERT_C - hyst
#define LIGHT_ENABLED     1        // photocell: 5V -> LDR -> A1, 10k A1 -> GND
#define LIGHT_PIN         A1       // read with DEFAULT (5V) reference
#define LIGHT_SAMPLE_MS   1000UL   // photocell sampling interval
#define REF_SETTLE_MS     50UL     // wait after DEFAULT->INTERNAL1V1 before LM35
#define SHOW_LIGHT_ON_LCD 1        // "L45%" top-right of the LCD
#define AUTOSLEEP_DEFAULT_ON  1    // sleeping face when dark
#define AUTOSLEEP_PCT     10       // dark below this %, bright at >= pct + hyst
#define AUTOSLEEP_HYST    5
#define AUTOSLEEP_DELAY_MS 10000UL // must stay dark this long
#define SCANNER_ENABLED   0        // NRF24L01+ DISABLED for robot build
#define NRF_CE_PIN        48
#define NRF_CSN_PIN       49       // SCK 52, MOSI 51, MISO 50 (hardware SPI)
#define SCAN_CH_PER_LOOP  3        // channels per loop() call (~1.5 ms), yields to ESP RX
#define SCAN_DEFAULT_S    60       // auto-off after this many seconds
#define SCAN_LCD_MS       1000UL   // bar graph refresh / decay interval

// --- Health monitoring -----------------------------------------------
#define KUKU_FW_VERSION     "1.9.0"
#define HEALTH_ENABLED      1
#define HEARTBEAT_MS        300000UL  // 5 min
#define NRF_PROBE_MS        30000UL
#define ESP_SILENT_MS       120000UL  // no ESP byte for this long -> ESP down + AT+RST
#define LDR_STUCK_MS        30000UL   // raw 0 or 1023 this long -> LDR fault
#define LM35_MAX_C          60.0
#define CMD_DEDUPE_MS       3000UL    // identical payload within this window is dropped
// Soft watchdog: WDT in *interrupt-only* mode (never WDE). The stock
// ATmegaBOOT_168_atmega1280 bootloader is built without WATCHDOG_MODS and does
// not clear WDRF/WDE, so a real WDT reset would loop in the bootloader until
// power-cycle. The ISR instead does a clean software restart (jmp 0).
#define SOFT_WDT_ENABLED    1
#define SOFT_WDT_TICKS      4         // x 8 s without kukuFeed() -> restart (24-32 s)
#define SCAN_FRAME_TICKS    2         // waterfall frame every N x SCAN_LCD_MS (event "scan":"frame")

#define NAV_CAUTION_MS       15000UL
#define NAV_CLEAR_RUN_MS      3000UL
#define NAV_MAX_RECOVERIES    3
