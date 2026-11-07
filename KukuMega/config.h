// =====================================================================
// config.h  --  Kuku Mega Wi-Fi Emotion Display + Robot chassis
// Non-secret hardware and application configuration.
// Edit values here. Do NOT put credentials here.
//
// Authoritative pin map (robot wiring):
//   L293D Motor Shield stacked on Mega -- uses D3,D4,D5,D6,D7,D8,D11,D12.
//   Two TT DC motors on M1 / M2 via AFMotor. Power from EXT_PWR only;
//   REMOVE the shield PWR jumper so motor supply is not back-fed from USB.
//   US pan servo: SERVO_2/D10; VCC = MB102 5V (preferred) or strong 5V rail
//   (NOT EXT_PWR) with common GND. SERVO_CONTINUOUS=1 uses ~270 deg FOV
//   bursts + STOP 1500 us (MG90S 360 continuous).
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
#define ROBOT_ENABLED       1
#define ROBOT_AUTOSTART     0       // 0=boot IDLE (USB desk); 1=drive immediately
#define MOTOR_SPEED_DEFAULT 220     // 0..255 AFMotor PWM
#define MOTOR_SPEED_TURN    160
#define MOTOR_RAMP_MS       150     // soft accel/decel window (~100-200ms)
#define MOTOR_RAMP_STEP     25      // PWM steps per ramp tick
#define MANUAL_TIMEOUT_MS   30000UL // manual mode auto-off if idle
#define MANUAL_MOVE_MS_DEF  2500UL  // timed manual burst 2.5s @ full PWM; cliffIgn whole burst
#define OBS_MQTT_MIN_MS     60000UL // obstacle MQTT evt at most 1/min
#define SERVO_PIN           10      // shield SERVO_2 (Mega D10 = PB4 / OC2A)
// Servo power: VCC from MB102 5V, GND common with Mega, signal on D10 (shield SERVO_2).
// Weak/no motion when servo draws only USB 5V; prefer MB102 5V for servo VCC.
// Timer note (Mega 1280): servo is GPIO bit-bang on D10 (PB4/OC2A; NO Servo.h/Timer5).
// AFMotor uses Timer1 (M1/D11) & Timer3 (M2/D3), deferred until robot drive.
// tone()/buzzer uses Timer2 -- ServoPulse.h reclaims COM2A & COM2B after every tone().
//
// *** SERVO MODE: continuous MG90S on SER2/D10 - degree BURSTS then STOP (FOV max 270, NEVER full 360 rev) ***
// Holding 1000/2000us for seconds = many revolutions. Never hold non-neutral for long.
// Look-around = timed bursts totaling ~SERVO_LOOK_FOV_DEG (270) -> STOP 1500us -> ping.
// Pattern: center -> L (~135) -> across to R (~270 travel) -> return C (~135).
// Calibrate SERVO_BURST_MS_* so one side nudge ~= SERVO_BURST_DEG (135); keep 1000/2000.
// For true position-hold, set SERVO_CONTINUOUS 0 / SERVO_180 1 and swap to 180 deg servo.
#define SERVO_CONTINUOUS         1
#define SERVO_180                0   // set 1 when swapping to true 180 positional horn
#define SERVO_US_MIN          1000   // continuous: full speed one way (CW)
#define SERVO_US_MID          1500   // STOP / neutral (always end here)
#define SERVO_US_MAX          2000   // continuous: full speed other way (CCW)
#define SERVO_US_CW           1000   // full-speed CW (proven visible; 1250 was marginal/dead)
#define SERVO_US_CCW          2000   // full-speed CCW (proven visible; 1750 was marginal/dead)
#define SERVO_US_STOP         SERVO_US_MID
// Logical look targets (degrees from center map for LCD/Serial labels)
#define SERVO_ANGLE_LEFT         0   // logical L label (~135 deg left of forward)
#define SERVO_ANGLE_CENTER      90
#define SERVO_ANGLE_RIGHT      180   // logical R label (~135 deg right of forward)
#define SERVO_FOV_MAX_DEG      270   // HARD CAP: never command a full 360 rev; L..R within 270
#define SERVO_LOOK_FOV_DEG     270   // default US analyze-around total FOV (L..R); <= SERVO_FOV_MAX_DEG
#define SERVO_BURST_DEG        135   // each L/R nudge from center (~half of FOV)
#define SERVO_MS_PER_DEG      (900.0f / 90.0f)  // observed ~90deg@900ms (~10 ms/deg)
#define SERVO_BURST_MS_LEFT   2200UL // ~135deg+ margin @ 1000/2000 (visible when MB102 5V present)
#define SERVO_BURST_MS_RIGHT  2200UL // L->R travel = 4400ms ~270deg+
#define SERVO_STOP_MS          600UL // hard STOP settle before reverse
#define SERVO_HOLD_MS         SERVO_STOP_MS  // continuous: never long-hold drive pulses
#define SERVO_SETTLE_MS        200UL
// When ROBOT_AUTOSTART=0 / robot off: optional periodic US-on-servo L/C/R pan (no chassis).
#define SERVO_US_IDLE_SCAN       0       // 0=no unsolicited idle pan (desk quiet)
#define SERVO_BOOT_FORCE_PAN     0       // 0=skip boot FOV forceIdlePan
#define SERVO_BOOT_FOV_PAN       0       // 0=boot selftest STOP-only (no 1000/2000 spin)
#define SERVO_IDLE_SCAN_MS       10000UL // period between idle pan cycles
#define US_TRIG_PIN         24
#define US_ECHO_PIN         26
#define US_MAX_CM           200
#define US_OBSTACLE_CM      22      // stop / scan if closer than this (~20-25 cm)
#define US_CLEAR_CM         30
#define CLIFF_PIN           28      // TCRT5000 digital D0
#define CLIFF_ACTIVE_LOW    1       // LOW = no reflection = edge/cliff
#define NAV_TICK_MS         50UL
#define NAV_REVERSE_MS      450UL
#define NAV_TURN_MS         550UL
// Cliff debounce (desk/open-air): one reverse+turn, then HOLD until ground returns.
// Prevents reverse thrash + Telegram flood + tone spam stealing Timer2.
#define CLIFF_MQTT_MIN_MS      60000UL  // MQTT cliff evt at most 1/min
#define CLIFF_RETRIGGER_MS     8000UL   // min gap between cliff reverse entries
#define CLIFF_HOLD_AFTER       1        // after reverse+turn, HOLD motors if still cliff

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
//   kuku/<DEVICE_ID>/command    -- subscribe (QoS 0, bounded <=160 B JSON commands)
//   kuku/<DEVICE_ID>/status     -- publish retained (online / LWT offline)
//   kuku/<DEVICE_ID>/event      -- publish non-retained (ACKs, alerts, nav/scan events)
//   kuku/<DEVICE_ID>/telemetry  -- publish retained (periodic temp/light/IR snapshot)
//   kuku/<DEVICE_ID>/health     -- publish retained ready/reconnected + heartbeats/modules

// --- MQTT Settings ---------------------------------------------------
// PubSubClient packet buffer -- must fit the largest incoming or outgoing payload.
// Max command payload = 160 bytes; full health report ~260 bytes + MQTT framing.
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
#define CMD_MAX_BYTES    160
// Supported protocol version.
#define CMD_VERSION      1

// --- TTL -------------------------------------------------------------
// If a command includes "ttl" (seconds), revert to neutral after expiry.
// 0 means no TTL.
#define TTL_NONE   0

// --- Sensors / Buzzer ------------------------------------------------
#define LM35_PIN          A0       // LM35 Vout (5V supply), INTERNAL1V1 ref
#define BUZZER_PIN        22       // passive buzzer via tone() / Buzzer.h (schematic v3)
#define BUZZER_ENABLED    1        // 1 = Buzzer.h on D22 (DFPlayer removed)
#define CHIME_ON_FACE     1        // face-change chimes via Buzzer.h
#define SHOW_TEMP_ON_LCD  1        // small temp readout top-left of the LCD
#define SENSOR_SAMPLE_MS  5000UL   // LM35 sampling interval
#define TELEMETRY_INTERVAL_MS 60000UL  // periodic telemetry publish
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
#define KUKU_FW_VERSION     "1.8.42c-ser2-quiet"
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
