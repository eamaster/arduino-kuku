# Kuku Mega — Wi-Fi Expressive Companion & Autonomous/Teleoperated Robot

**Firmware:** `1.9.0` · **MCU:** Arduino Mega 1280 (`arduino:avr:mega:cpu=atmega1280`) · **Transport:** ESP-01 (`ESP8266` AT @ `115200` baud) + MQTT v3.1.1 · **Cloud:** Cloudflare Serverless (Workers & Pages) + OpenClaw VPS + Telegram + MQTTX

**Kuku** is an embedded physical companion and differential-drive robot built on an **Arduino Mega 1280**. It renders expressive animated faces, word-wrapped speech bubbles, and live sensor/navigation telemetry on a **Nokia 5110 (`PCD8544`)** LCD while driving a 2WD **L293D (`AFMotor`)** chassis (`M1`/`M2` at `976 Hz` Fast PWM) equipped with a `180°` positional pan servo (`SG90` / `MG90S`) on shield **`SERV_2` (`Mega D9`)**, **HY-SRF05** ultrasonic ranger, dual ground/cliff IR sensors (**TCRT5000** + downward **HW-201**), **LM35** thermometer, **LDR** ambient light sensor, and passive chime **buzzer**.

Over Wi-Fi and MQTT, Kuku connects directly to cloud or LAN brokers to pair with **Cloudflare Serverless** (zero-VPS Telegram Bot on Cloudflare Workers + live HTML5 Radar Dashboard on Cloudflare Pages), **OpenClaw** on a Linux VPS (for AI-driven expressions and rate-limited Telegram health/navigation alerts), **MQTTX (`mqttx.app`)**, and the local Node.js/TypeScript CLI in [`bridge/`](./bridge).

---

## Table of Contents

1. [System Architecture](#1-system-architecture)
2. [Repository Structure](#2-repository-structure)
3. [Hardware Architecture, Pin Map & Power Rules](#3-hardware-architecture-pin-map--power-rules)
4. [AVR Timer Ownership & Hardware Constraints](#4-avr-timer-ownership--hardware-constraints)
5. [Firmware Architecture (`KukuMega/`)](#5-firmware-architecture-kukumega)
6. [Complete MQTT Protocol Reference](#6-complete-mqtt-protocol-reference)
7. [Cloudflare Serverless Extension (`cloudflare/`)](#7-cloudflare-serverless-extension-cloudflare)
8. [OpenClaw on VPS Integration (`~/kuku-bridge/` & `vps/`)](#8-openclaw-on-vps-integration-kuku-bridge--vps)
9. [MQTTX (`mqttx.app`) Complete Setup & Testing Guide](#9-mqttx-mqttxapp-complete-setup--testing-guide)
10. [Host CLI, TypeScript Bridge & Optional LAN Broker (`bridge/`)](#10-host-cli-typescript-bridge--optional-lan-broker-bridge)
11. [Building, Flashing & USB Serial Desk Console](#11-building-flashing--usb-serial-desk-console)
12. [Standalone Hardware Diagnostics (`diagnostics/`)](#12-standalone-hardware-diagnostics-diagnostics)
13. [Troubleshooting](#13-troubleshooting)

---

## 1. System Architecture

### Primary Topology: Direct Public MQTT Broker (PC-Independent & Multi-Cloud)

In production, the Mega's ESP-01 joins 2.4 GHz Wi-Fi via DHCP and opens a plain TCP `:1883` connection directly to `broker.emqx.io` (or a reachable self-hosted Mosquitto broker). No local PC or paid VPS needs to stay powered on.

```mermaid
flowchart TD
    subgraph Robot["Kuku Robot (Arduino Mega 1280)"]
        MCU["KukuMega FW 1.9.0<br/>Zero-heap C++ / Soft WDT"]
        LCD["Nokia 5110 LCD<br/>PORTC D30-D34 (~8.5ms blit)"]
        DRV["L293D Shield (M1/M2 @ 976 Hz)<br/>+ 180° Servo on SERV_2 (D9)"]
        SNS["HY-SRF05 (D24/D26)<br/>HW-201 (D23) + TCRT5000 (D28)<br/>LM35 (A0) + LDR (A1) + Buzzer (D22)"]
        ESP["ESP-01 (ESP-AT)<br/>Serial2 D16/D17 @ 115200"]
        MCU --> LCD
        MCU --> DRV
        SNS --> MCU
        MCU <--> ESP
    end

    BROKER(("MQTT Broker<br/>broker.emqx.io<br/>TCP :1883 / WSS :8084"))

    subgraph Cloudflare["Cloudflare Edge (Account: 767ce92674d0bd477eef696c995faf16)"]
        CF_WORKER["Cloudflare Worker<br/>(kuku-controller)<br/>Telegram Bot Webhook & REST API"]
        CF_PAGES["Cloudflare Pages<br/>(kuku-dashboard)<br/>Live HTML5 Radar & Telemetry WebApp"]
    end

    subgraph VPS["OpenClaw Linux VPS (~/kuku-bridge/)"]
        HN["health-notify.js<br/>(kuku-health-notify.service)"]
        OC["OpenClaw Agent Skills<br/>kuku-sensors + kuku-face"]
        CLI_VPS["sensors.js / kuku-robot<br/>kuku-brain"]
        TG_VPS["Telegram Bot Channel"]
        OC --> CLI_VPS
        HN --> TG_VPS
    end

    subgraph Clients["Clients & Users"]
        TG["Telegram Users"]
        WEB["Browser / Mobile Dashboard"]
        MQTTX["MQTTX Web / Desktop"]
        HOST["bridge/send.js (Local Host)"]
    end

    ESP <-->|"TCP :1883 (kuku/<DEVICE_ID>/#)"| BROKER

    %% Cloudflare Connections
    TG <-->|"HTTPS Webhook"| CF_WORKER
    CF_WORKER -->|"MQTT over WSS :8084"| BROKER
    WEB <-->|"MQTT over WSS :8084"| BROKER
    CF_PAGES -.->|"Serves WebApp"| WEB

    %% VPS Connections
    BROKER <-->|"TCP :1883"| HN
    CLI_VPS <-->|"TCP :1883"| BROKER

    %% Direct Clients
    MQTTX <-->|"WSS :8084/mqtt or TCP :1883"| BROKER
    HOST <-->|"TCP :1883"| BROKER
```

> [!IMPORTANT]
> **Why Plain TCP `:1883` (`broker.emqx.io`) Instead of `:8883` TLS?**
> An ATmega1280 (`8 KB` SRAM) paired with standard 1 MB ESP-01 AT firmware cannot run TLS 1.3 + SNI required by cloud serverless `:8883` endpoints, and some residential ISPs block outbound port `1883` to custom VPS IP ranges while permitting `broker.emqx.io:1883`. Because public brokers share a global topic namespace, **always set `DEVICE_ID` in `KukuMega/secrets.h` and `bridge/.env` to a unique, non-guessable slug** (e.g. `kuku-<random-alphanumeric>`).

### Optional Fallback Topology: Local LAN Broker + Cloud Forwarder

If the Wi-Fi network has no direct internet route from ESP-01 or blocks all external `:1883` destinations:

1. Run `npm run broker` in [`bridge/`](./bridge) (`local_mqtt_broker.mjs` binds Aedes to `0.0.0.0:1883` with `maxClientsIdLength: 64`) and point `MQTT_HOST` in `KukuMega/secrets.h` to the host PC's reserved LAN IP.
2. Optionally run `npm run lan-cloud` (`lan_cloud_bridge.mjs`) to mirror `kuku/<DEVICE_ID>/#` bidirectionally between the LAN broker and an upstream VPS broker (`MQTT_CLOUD_URL`) with 15-second loop deduplication.

---

## 2. Repository Structure

```text
arduino-kuku/
├── .gitignore                        # Protects secrets.h, .env, build artifacts & logs
├── README.md                         # System architecture, MQTT, OpenClaw VPS & MQTTX guide
├── .vscode/
│   └── arduino.json                  # VS Code Arduino configuration (ATmega1280)
├── KukuMega/                         # Production Arduino Mega 1280 Firmware
│   ├── KukuMega.ino                  # Entry point, setup/loop orchestration, MQTT dispatch & Serial CLI
│   ├── config.h                      # Authoritative pin assignments, thresholds & feature flags
│   ├── secrets.example.h             # Safe template for Wi-Fi & MQTT credentials
│   ├── secrets.h                     # Local untracked Wi-Fi & MQTT credentials (gitignored)
│   ├── ServoPulse.h                  # Timer2 COM2A/B reclaim, 50 Hz GPIO servo driver & UART idle hook
│   ├── Ultrasonic.h                  # Single-source HY-SRF05 trigger/echo helper with missed-echo retry
│   ├── BootSelfTest.h                # Pre-MQTT electrical self-test for SERV_2 (D9), US, IR, LM35 & LDR
│   ├── Buzzer.h                      # Non-blocking PROGMEM chime sequencer on D22 with Timer2 reclaim
│   ├── CommandParser.h               # Zero-heap bounded JSON parser (<=160 B, 13 command types)
│   ├── DisplayRenderer.h             # 84x48 PCD8544 faces, HUD, word-wrap speech & PORTC bit-bang
│   ├── Health.h                      # .init3 MCUSR capture, interrupt-only soft WDT & freeRam()
│   ├── IR.h                          # Downward HW-201 ground/cliff sensor wrapper on D23
│   ├── Motors.h                      # Configurable AFMotor driver, 976 Hz Fast PWM & reversal dead-time
│   ├── RobotNav.h                    # OFF/AUTO/MANUAL state machine, debounced cliff & 180-deg US scan
│   ├── Scanner.h                     # Optional NRF24L01+ 126-channel 2.4 GHz RPD spectrum scanner
│   ├── Sensors.h                     # LM35 (INTERNAL1V1) + LDR (DEFAULT 5V) ADC reference-settle manager
│   ├── Settings.h                    # Wear-leveled EEPROM settings (0x10, magic + v3 + CRC-8)
│   ├── StateManager.h                # Emotion state, TTL auto-revert & offline display delay
│   ├── Voice.h                       # Optional DFPlayer Mini Serial3 driver (disabled by default)
│   └── WiFiMqttManager.h             # Raw Serial2 ESP-AT state machine, full-duplex EspTcpClient & MQTT
├── cloudflare/                       # Serverless Cloudflare Extension (Account: 767ce92674d0bd477eef696c995faf16)
│   ├── README.md                     # Cloudflare architecture & step-by-step setup guide
│   ├── deploy_cloudflare.ps1         # Windows PowerShell deployment script (Wrangler)
│   ├── deploy_cloudflare.sh          # Linux/macOS Bash deployment script (Wrangler)
│   ├── worker/                       # Cloudflare Worker: Telegram Bot Webhook & REST API
│   │   ├── wrangler.toml             # Edge configuration & environment bindings
│   │   ├── package.json
│   │   └── src/
│   │       ├── index.js              # Worker routing (/webhook, /api/command, /api/health)
│   │       ├── mqtt.js               # Zero-dependency MQTT 3.1.1 WebSocket publisher
│   │       └── commands.js           # Unified command parser (matching VPS & firmware)
│   └── dashboard/                    # Cloudflare Pages: Real-time HTML5 Radar & Telemetry WebApp
│       ├── index.html                # Standalone responsive UI with live radar canvas & joystick
│       ├── package.json
│       └── _headers                  # Security & CORS headers
├── bridge/                           # Host Node.js CLI, TypeScript Bridge & Optional LAN Broker
│   ├── package.json                  # Scripts: send, demo, typecheck, broker, lan-cloud
│   ├── .env.example                  # Safe template for broker & DEVICE_ID env vars
│   ├── .env                          # Local untracked broker & DEVICE_ID config (gitignored)
│   ├── config.js                     # Single shared configuration, topic builder & validation schema
│   ├── config.d.ts                   # TypeScript declarations for config.js
│   ├── send.js                       # Unified CLI for all 13 firmware commands + live topic watcher
│   ├── bridge.ts                     # TypeScript OpenClaw integration module & demo runner
│   ├── local_mqtt_broker.mjs         # Optional LAN Aedes MQTT broker (0.0.0.0:1883)
│   └── lan_cloud_bridge.mjs          # Optional loop-safe LAN <-> Cloud MQTT forwarder
├── vps/                              # OpenClaw Cloud VPS Integration & Deployment
│   ├── deploy_vps.sh                 # Idempotent updater for ~/kuku-bridge/ & kuku-health-notify.service
│   ├── sensors.js                    # Unified zero-hardcoding VPS MQTT CLI for all Kuku functions
│   ├── health-notify-robotText.js    # Canonical Telegram formatter for robot boot/mode/nav events
│   └── kuku-robot                    # VPS CLI wrapper invoking `node sensors.js robot "$@"`
├── diagnostics/                      # Standalone Hardware Isolation Sketches
│   ├── MegaESP_Diagnostic/           # Serial2 ESP-01 baud auto-detect, AT+GMR, CWLAP & live passthrough
│   ├── EspNetProbe/                  # Router gateway, DNS, and MQTT TCP (:1883) reachability probe
│   ├── MotorOnlyTest/                # L293D shield M1/M2/M3/M4 & 976 Hz OCR1A/OCR3C register test
│   ├── ServoPulseTest/               # Standalone SERV_2 (D9) & SER1 (D10) 50 Hz scope & angle test
│   ├── LM35_Buzzer_Test/             # D22 passive buzzer + A0 LM35 5V vs 1.1V reference check
│   ├── LDR_Diag/                     # A0..A3 raw ADC monitor & DEFAULT <-> INTERNAL1V1 settle profiler
│   └── NRF_Diag/                     # SPI NRF24L01+ 126-channel RPD sweep test
└── tools/                            # Local CLI build helper (binary gitignored)
    └── LICENSE.txt
```

---

## 3. Hardware Architecture, Pin Map & Power Rules

### Authoritative Pin Map (Arduino Mega 1280)

| Subsystem | Module / Part | Mega Pin(s) | Direction / Signal Details |
| :--- | :--- | :--- | :--- |
| **Motor Shield** | L293D Shield v1 (`AFMotor`) | `D3, D4, D5, D6, D7, D8, D11, D12` | Stacked shield. `D7` = `MOTORENABLE` (`/OE`, active LOW, read via `PINH4`), `D8` = `MOTORDATA`, `D12` = `MOTORLATCH`, `D4` = `MOTORCLK`. |
| **Left Wheel** | TT DC Gearmotor (`M1`) | `D11` (`PB5` / `OC1A`) | Timer1 `976 Hz` 8-bit Fast PWM (`OCR1A`, `MOTOR_LEFT_POLARITY`). Constructed lazily on first robot activation. |
| **Right Wheel** | TT DC Gearmotor (`M2`) | `D3` (`PE5` / `OC3C`) | Timer3 `976 Hz` 8-bit Fast PWM (`OCR3C`, `MOTOR_RIGHT_POLARITY`). Constructed lazily on first robot activation. |
| **US Pan Servo** | `SG90` / `MG90S` (`Continuous 360` or `180° Positional`) | `D9` (`PH6` / `OC2B` / shield `SERV_2`) | Pure GPIO 50 Hz bit-bang via `ServoPulse.h`. In continuous mode (`SERVO_CONTINUOUS = 1`), executes a slow gentle 180° front stepped crawl (full-torque kicks at `1500 ± SERVO_CONT_DRIVE_US` interleaved with active 1500 µs braking: Center 90° -> Right 0° -> Left 180° -> Center 90°), strictly preventing full 360 rotations and wire wrapping while delivering full torque to turn the HY-SRF05 sensor. In positional mode (`SERVO_CONTINUOUS = 0`), executes a smooth 0°–180° sweep with 1° microstepping and step delays. Detaches `LOW` for `0 mA` idle current. Shield `SER1` (`SERVO_1`) is `D10` (`PB4` / `OC2A`). |
| **Wi-Fi / MQTT** | ESP-01 (`ESP8266` ESP-AT) | `D16` (`TX2`), `D17` (`RX2`) | Hardware `Serial2` @ `115200`. `D16` -> `1 kΩ / 2.2 kΩ` divider -> `ESP RXD`; `ESP TXD` -> `D17` direct. |
| **Buzzer** | Passive Piezo + NPN Driver | `D22` | `tone()` via `Buzzer.h` (clamped `<= 400 ms` per note; never on `D8` because shield owns `D8`). |
| **Ground IR** | HW-201 Digital IR | `D23` | Mounted **under chassis facing down**: 2 physical LEDs on sensor board (Power + Detection). Solid floor = **both LEDs lit** (`LOW`). Hole / space at bottom = **detection LED turns OFF** (`HIGH`), triggering instant forward-stop safety. |
| **Ultrasonic** | HY-SRF05 | `D24` (`Trig`), `D26` (`Echo`) | Obstacle threshold `< 22 cm` (`US_OBSTACLE_CM`), clear `>= 30 cm` (`US_CLEAR_CM`), max `200 cm`. |
| **Cliff IR** | TCRT5000 (`D0` digital) | `D28` | `INPUT_PULLUP`; `LOW` (`CLIFF_ACTIVE_LOW = 1`) = edge / cliff detected. |
| **LCD Display** | Nokia 5110 (`PCD8544` 84×48) | `D30..D34` (`PORTC`) | `RST=D30, CE=D31, DC=D32, DIN=D33, CLK=D34` — **each** via an independent `1 kΩ / 2.2 kΩ` 5V->3.3V divider. |
| **Temperature** | LM35 Analog Sensor | `A0` | Sampled every `5 s` using `INTERNAL1V1` (`1.1 V` reference, 16-sample average). |
| **Ambient Light** | LDR Photocell + `10 kΩ` | `A1` | `5V -> LDR -> A1 -> 10 kΩ -> GND`, sampled every `1 s` with `DEFAULT` (`5 V`) reference. |
| **RF Scanner** *(opt)* | NRF24L01+ (`SCANNER_ENABLED=0`) | `D48` (`CE`), `D49` (`CSN`), `D50-D52` | Disabled in default robot build; uses hardware SPI (`MISO=50, MOSI=51, SCK=52`). |
| **Voice** *(opt)* | DFPlayer Mini (`VOICE_ENABLED=0`) | `D14` (`TX3`), `D15` (`RX3`) | Removed in schematic v3 in favor of `D22` buzzer; `Serial3` pins free. |

### Four Non-Negotiable Power & Wiring Rules

1. **L293D Shield `EXT_PWR` & `PWR` Jumper OFF**: Power the motor shield exclusively through its `EXT_PWR` terminal block (e.g. 4×AA battery pack) and **remove the yellow `PWR` jumper** so motor stall current cannot brown out the Mega's USB 5V rail.
2. **ESP-01 & Nokia 5110 on Dedicated `MB102 3.3V` Rail**: Never power the ESP-01 from the Mega's onboard `3.3V` pin (~50 mA max; ESP-01 Wi-Fi TX peaks exceed `250 mA`). Use an `MB102` `3.3V` rail with a **`220 µF` electrolytic capacitor** across `3.3V` and `GND` near the ESP-01, and pull `CH_PD`, `RST`, `GPIO0`, and `GPIO2` to `3.3V` through `10 kΩ` resistors.
3. **`SERV_2` (`D9`) Servo on Solid 5V Rail**: Supply servo `VCC` (red wire) from a solid `5V` rail (e.g. `MB102 5V`), connect signal to shield **`SERV_2` (`Mega D9`)**, and tie `GND` together (`BootSelfTest.h` emits `"servo":"pulse_ok"` once the 10-frame electrical scope and `90°` centering frames pass).
4. **Common Ground**: Tie `GND` of the Arduino Mega, `MB102` supply, and `EXT_PWR` battery pack together.

---

## 4. AVR Timer Ownership & Hardware Constraints

Careful timer partitioning prevents motor PWM, buzzer tones, servo pulses, and `115200` baud UART interrupts from corrupting one another on the ATmega1280:

| AVR Resource | Owner in `KukuMega` | Pins / Registers | Coexistence Rule |
| :--- | :--- | :--- | :--- |
| **Timer0** | Arduino Core | `millis()`, `micros()`, `delay()` | Left untouched so all non-blocking state machines keep accurate time. |
| **Timer1** | `AFMotor` `M1` + Boot Scope | `D11` (`PB5` / `OC1A` / `OCR1A`) | Used once at early boot (`selftestScopePin_()`) before `AF_DCMotor` exists, then owned by `M1` at `976 Hz` (`clk/64` 8-bit Fast PWM in `Motors::rearmPwm()`). |
| **Timer2** | `tone()` (`Buzzer.h`) | `D22` ISR; HW pins `D9` (`OC2B`), `D10` (`OC2A`) | **Critical:** `tone()` configures Timer2, whose hardware compare outputs share shield **`SERV_2` (`D9` / `OC2B`)** and **`SER1` (`D10` / `OC2A`)**. `servoReclaimTimer2()` in [`ServoPulse.h`](./KukuMega/ServoPulse.h) clears `COM2A1:0` and `COM2B1:0` in `TCCR2A` after every `tone()`/`noTone()` and inside `Buzzer::loop()`. |
| **Timer3** | `AFMotor` `M2` | `D3` (`PE5` / `OC3C` / `OCR3C`) | Re-armed at `976 Hz` (`clk/64` 8-bit Fast PWM) alongside `/OE` (`D7` LOW) on every move; `PINH`/`PINB` registers are read directly instead of `digitalRead()` to avoid `wiring_digital.c` `turnOffPWM()`. |
| **Timer5** | *Intentionally Unused* | — | Standard `Servo.h` is **not used** so Timer5 ISRs never delay `Serial2` RX interrupts or fight `AFMotor`. |

---

## 5. Firmware Architecture (`KukuMega/`)

- **Zero-Heap Memory Budget**: Uses ~`4.4 KB` (`54%`, leaving ~`3.1 KB` free runtime SRAM) of the ATmega1280's `8 KB` SRAM and ~`71.0 KB` (`55%`) of `126 KB` Flash. Dynamic `String` allocation and `ArduinoJson` heap trees are completely avoided in [`KukuMega/`](./KukuMega); all MQTT packets, AT commands, and JSON responses use bounded stack/static buffers and `PROGMEM` format strings (`snprintf_P` / `PSTR`).
- **Fast `PORTC` LCD Bit-Bang (`DisplayRenderer::showRaw()`)**: Standard `Adafruit_PCD8544::display()` takes `~63 ms` over `digitalWrite()`, which overflows the 64-byte `Serial2` RX ring buffer during `115200` baud `+IPD` bursts (`~5.5 ms` per 64 bytes). `DisplayRenderer.h` bit-bangs `PORTC` directly in **`~8.5 ms`** and skips non-urgent redraws whenever `Serial2.available() > 0`.
  - **HUD Layout**: Temperature (`27.4C`, top-left), Ambient Light (`L45%`, top-right), Health Alert (`!`, bottom-left if any module is down), Robot Strip (`45c C D` = distance cm, servo `L/C/R`, state code, bottom-center), Ground IR indicator (`)` arc when floor reflection present), Connection Dot (`3×3` filled dot, bottom-right when MQTT connected), 8 animated blinking faces, and 3-line × 14-char word-wrapped speech bubble (`cmd:"say"`).
- **Full-Duplex `+IPD` TCP Client (`WiFiMqttManager.h`)**: Implements Arduino's `Client` interface (`EspTcpClient`) over raw `AT+CIPSTART` / `AT+CIPSEND` / `+IPD,<len>:` with a 256-byte ring buffer, sliding control-only response window during `AT+CIPSEND` (so interleaved inbound commands never mask `SEND OK`), `SERVO_IDLE_HOOK()` UART draining during 20 ms servo frames, exponential reconnect backoff (`2 s -> 60 s`), live `AT+CWJAP?` RSSI queries, and live `AT+CWLAP` Wi-Fi AP scanning.
- **Bootloader-Safe Soft Watchdog (`Health.h`)**: The stock `ATmegaBOOT_168_atmega1280` bootloader does not clear `MCUSR`/`WDE` on reset and will infinite-loop on a hardware WDT reset. `Health.h` places `mcusrInit()` in `.init3` to capture the reset cause (`por`, `ext`, `bor`, `wdt`, `soft`) and runs the AVR watchdog in **interrupt-only mode** (`WDIE`, `4 × 8 s = 24–32 s`), jumping cleanly to `0x0000` (`jmp 0`) if the main loop ever hangs.
- **Navigation Modes (`RobotNav.h`)**:
  - **`OFF` (`IDLE`)**: Default on boot (`ROBOT_AUTOSTART = 0`). Motors de-energized; ultrasonic distance updates on LCD every `500 ms`; `SERV_2` (`D9`) centers cleanly at `90°` (`1500 µs` for `480 ms`) on boot and detaches `LOW` (`0 mA` idle) until `span`/`scan` or `AUTO` obstacle avoidance runs.
  - **`AUTO`**: Strict safety priority stack: **`Emergency Stop > Hole / Cliff (downward D23 HW-201 + D28 TCRT5000) > Ultrasonic Obstacle (< 22 cm) > Cruise`**. Whenever one IR LED turns off (hole or open space at bottom), forward movement stops immediately; Kuku reverses (`450 ms`), turns (`550 ms`), and if still over open air, enters **`CLIFF_HOLD` (`H`)** with motors stopped until solid ground returns. On ultrasonic obstacle `< 22 cm`, Kuku stops, performs a bounded positional L/R/C watch-around scan on `SERV_2` (`150° -> 30° -> 90°` FRONT), and turns toward the clearer side with 15 ms H-bridge reversal dead-time.
  - **`MANUAL`**: Driven by discrete commands (`fwd`, `back`, `left`, `right`, `stop`, `scan`, `span`). Whenever one IR LED turns off (hole/space at bottom), **forward movement (`fwd`) is strictly rejected and stopped immediately**, while rescue moves (`back`, `left`, `right`) remain permitted to steer away from the drop-off. Timed moves default to `1800 ms` (`MANUAL_MOVE_MS_DEF`) at full kick-PWM (`255`, overcoming TT gearmotor static friction), latched after `AT+CIPSEND` finishes so network TX latency never shortens wheel roll. Automatically reverts to `OFF` after `30 s` of inactivity (`MANUAL_TIMEOUT_MS`).
  - **Single-Character `st` State Codes**: `I`=IDLE, `D`=DRIVE, `S`=STOPPED, `L`=SCAN_LEFT, `C`=SCAN_CENTER, `R`=SCAN_RIGHT, `X`=DECIDE, `B`=REVERSE, `l`=TURN_LEFT, `r`=TURN_RIGHT, `E`=CLIFF_REVERSE, `H`=CLIFF_HOLD, `M`=MANUAL_MOVE.

---

## 6. Complete MQTT Protocol Reference

### Device Identity vs. Session Client ID (Preventing Error `142`)

| Parameter | Example Value | Purpose |
| :--- | :--- | :--- |
| `DEVICE_ID` | `mega1280-kuku-01` | Builds **topic paths** (`kuku/<DEVICE_ID>/...`). Must be identical in `KukuMega/secrets.h`, `bridge/.env`, VPS `~/kuku-bridge/.env`, and MQTTX topic subscriptions. |
| `MQTT_CLIENT_ID` | `kuku-mcu-mega1280-kuku-01` | Identifies the Mega's **TCP session** on the broker. Every other client (MQTTX, OpenClaw VPS, `bridge/send.js`) **must use its own unique Client ID**—reusing `MQTT_CLIENT_ID` causes the broker to kick the Mega offline with **`Session taken over (Code: 142)`**. |

### Topic Map

| Topic | Direction (MCU) | QoS | Retained | Cadence & Purpose |
| :--- | :--- | :---: | :---: | :--- |
| `kuku/<DEVICE_ID>/command` | **Subscribe** | `0` | **No** (`false`) | Inbound JSON commands (`<= 160` bytes, `v: 1`, CRC-16 deduplicated over `3000 ms`; manual actions & modes bypass deduplication for zero latency). |
| `kuku/<DEVICE_ID>/status` | **Publish** (+ LWT) | `0` | **Yes** (`true`) | Online birth message & broker Last Will (`"online"` / `"offline"`). |
| `kuku/<DEVICE_ID>/event` | **Publish** | `0` | **No** (`false`) | Command ACKs, boot self-test result, robot mode/cliff/obstacle/scan events, temp alerts, light transitions, `wifiscan` chunks. |
| `kuku/<DEVICE_ID>/telemetry` | **Publish** | `0` | **Yes** (`true`) | Real-time live sensor streaming every `2.5 s` (and on `cmd:"temp"`): `tempC`, `lightPct`, `cm`, `l`, `c`, `r`, `ir`, `cliff`, `hole`, `pwm`. |
| `kuku/<DEVICE_ID>/health` | **Publish** | `0` | `ready`/`reconnected`: **Yes**<br/>`hb`/`module`/`health`: **No** | Boot `ready` / `reconnected` full report, `5 min` `hb` heartbeats, debounced `module` up/down alerts, and `cmd:"health"` replies. |

---

### All 13 Inbound Commands (`kuku/<DEVICE_ID>/command`)

Every command must be valid flat JSON, **`<= 160` bytes**, and include `"v": 1` (and an optional `"id": "..."` string up to 31 chars echoed in the ACK).

#### 1. Set Face Emotion (no `"cmd"` field)
Valid emotions: `neutral`, `happy`, `sad`, `angry`, `surprised`, `thinking`, `sleeping`, `offline`. Optional `"ttl"` (`0..86400` seconds; `0` or omitted = stay until changed).
```json
{"v":1,"id":"em-1","emotion":"happy","ttl":30}
```

#### 2. Robot Chassis & Pan Servo (`"cmd": "robot"`)
- **Query status**: `{"v":1,"id":"r-0","cmd":"robot"}`
- **Start autonomous navigation (`AUTO`)**: `{"v":1,"id":"r-1","cmd":"robot","on":true,"mode":"auto"}`
- **Stop robot (`OFF`)**: `{"v":1,"id":"r-2","cmd":"robot","on":false,"mode":"off"}`
- **Enter manual mode (`MANUAL`)**: `{"v":1,"id":"r-3","cmd":"robot","mode":"manual"}`
- **Set cruise PWM speed (`0..255`, default `240`)**: `{"v":1,"id":"r-s","cmd":"robot","speed":220}`
- **Manual drive / servo action** (`action`: `"fwd" | "back" | "left" | "right" | "stop" | "scan" | "span"`, optional `speed`: `0..255`, optional `ms`: `0..60000` [default `1800` ms]):
```json
{"v":1,"id":"r-4","cmd":"robot","mode":"manual","action":"fwd","speed":255,"ms":1800}
```
> `action:"span"` and `action:"scan"` sweep the `180°` positional servo on `SERV_2` (`D9`) across `150°` (L) -> `30°` (R) -> `90°` (FRONT) and return `{l, c, r}` ultrasonic distances in cm directly in the command ACK.

#### 3. Speech Bubble on LCD (`"cmd": "say"`)
Displays up to 3 word-wrapped lines (14 chars/line, max 48 chars; use `|` or `\n` for explicit line breaks) for `secs` (`2..120`, default `10`), then restores the face.
```json
{"v":1,"id":"s-1","cmd":"say","text":"Hello!|I am Kuku","secs":12}
```

#### 4. Immediate Temperature Sample (`"cmd": "temp"`)
Samples LM35 immediately, refreshes LCD & retained `/telemetry`, and publishes ACK on `/event`.
```json
{"v":1,"id":"t-1","cmd":"temp"}
```

#### 5. Immediate Ambient Light Sample (`"cmd": "light"`)
```json
{"v":1,"id":"l-1","cmd":"light"}
```

#### 6. Passive Buzzer Beep (`"cmd": "buzz"`)
`freq` in Hz (`50..10000`, default `2000`), `ms` duration (`10..3000`, clamped to `<= 400 ms` in hardware to protect Timer2).
```json
{"v":1,"id":"b-1","cmd":"buzz","freq":2400,"ms":200}
```

#### 7. High-Temperature Alert Threshold (`"cmd": "alert"`)
Sets threshold in `°C` (`0..100`, default `35`) and persists to EEPROM.
```json
{"v":1,"id":"al-1","cmd":"alert","tempC":38}
```

#### 8. Dark Auto-Sleep Configuration (`"cmd": "autosleep"`)
Enables/disables automatic `sleeping` face when `lightPct < pct` (`1..90`, default `10%`) for `10 s`; wakes at `pct + 5%`. Persisted to EEPROM.
```json
{"v":1,"id":"as-1","cmd":"autosleep","on":true,"pct":12}
```

#### 9. Ground/Cliff IR Configuration (`"cmd": "ir"`)
Queries or updates `D23` ground/cliff IR (`on`: bool, `react`: bool — whether open-air cliff briefly shows `surprised` + beep while driving in `AUTO`). Persisted to EEPROM.
```json
{"v":1,"id":"ir-1","cmd":"ir","on":true,"react":false}
```

#### 10. Full Health Report & Self-Recovery Tests (`"cmd": "health"`)
Replies on `kuku/<DEVICE_ID>/health` with live RSSI, free SRAM, uptime, reset cause, EEPROM config, LCD draw/push µs timings, and module health. Optional `"test"`: `"hang"` (triggers soft WDT reboot in ~24–32 s), `"espreset"` (issues `AT+RST` + full reconnect), or `"lm35" | "ldr" | "nrf"` (simulates 60 s sensor fault).
```json
{"v":1,"id":"h-1","cmd":"health"}
```

#### 11. Live 2.4 GHz Wi-Fi AP Scan (`"cmd": "wifiscan"`)
Runs `AT+CWLAP` while keeping MQTT TCP open (~8–12 s) and publishes chunked AP lists (`<= 16` strongest APs, 3 per packet) + connected home AP channel/RSSI on `/event`.
```json
{"v":1,"id":"wf-1","cmd":"wifiscan"}
```

#### 12 & 13. Optional NRF24 2.4 GHz Spectrum Scan (`"cmd": "scan"` / `"cmd": "scanreport"`)
*(Active only when `SCANNER_ENABLED = 1` in `config.h`.)*
```json
{"v":1,"id":"sc-1","cmd":"scan","on":true,"secs":60}
```
```json
{"v":1,"id":"sr-1","cmd":"scanreport"}
```

---

### Outbound Payload Schemas

#### `kuku/<DEVICE_ID>/status` (Retained)
```json
{"v":1,"id":"mega1280-kuku-01","status":"online"}
```
*(Broker publishes `{"v":1,"id":"mega1280-kuku-01","status":"offline"}` automatically on ungraceful disconnect via MQTT Last Will.)*

#### `kuku/<DEVICE_ID>/telemetry` (Retained, live every 2.5 s)
```json
{"v":1,"id":"mega1280-kuku-01","tempC":27.4,"lightPct":62,"light":62,"lightRaw":634,"cm":48,"dist":48,"l":96,"c":114,"r":6,"mode":"manual","st":"I","ir":1,"cliff":1,"hole":0,"pwm":255}
```

#### `kuku/<DEVICE_ID>/health` (`ready` / `reconnected` Retained; `hb` / `health` / `module` Non-Retained)
```json
{"v":1,"type":"ready","fw":"1.9.0","rst":"ext","joinMs":12090,"up":15,"ram":3085,"rssi":-62,"rc":0,"espRst":0,"cfg":[32,1,10,1,1,2,0],"lcdUs":[8588,8468],"blk":[0,0],"mod":{"lm35":1,"ldr":1,"esp":1,"ir":1,"lcd":"assumed"},"tempC":27.4,"lightPct":32}
```
- `cfg`: `[alertThresholdC, autoSleepOn, autoSleepPct, settingsFromEeprom, irOn, irSens, irReact]`
- `lcdUs`: `[lastDrawUs, lastPushUs]`
- Module transition event: `{"v":1,"type":"module","module":"lm35","state":"down"}` (or `"up"`).

#### Key `kuku/<DEVICE_ID>/event` Payloads
- **Boot robot self-test** (published once after `ready`):
  ```json
  {"v":1,"cmd":"robot","evt":"boot","fw":"1.9.0","motors":"pwm_ok","servo":"pulse_ok","ir":0,"tcrt":1,"us_cm":48}
  ```
- **Robot command ACK** (includes `"l","c","r"` on `scan`/`span` and `"status":true` on silent queries):
  ```json
  {"v":1,"id":"r-4","ok":true,"cmd":"robot","on":false,"mode":"manual","st":"M","cm":48,"spd":255,"action":"fwd"}
  ```
- **Robot autonomous events**:
  - Cliff hold (rate-limited `1/min`, `AUTO` only): `{"v":1,"cmd":"robot","evt":"cliff","tcrt":0,"ir":1}`
  - Ultrasonic obstacle (rate-limited `1/min`): `{"v":1,"cmd":"robot","evt":"obstacle","cm":18}`
  - Ultrasonic L/C/R scan result (`AUTO` mode): `{"v":1,"cmd":"robot","evt":"scan","l":96,"c":114,"r":6}`
- **Environment events**:
  - High-temp alert: `{"v":1,"id":"mega1280-kuku-01","alert":"temp_high","tempC":36.2}`
  - Ambient light transition: `{"v":1,"id":"mega1280-kuku-01","light":"dark","lightPct":4}` (`"dark"` / `"bright"`)
  - Ground IR state (`<= 1 per 30 s`): `{"v":1,"type":"ground_ir","state":"cliff","str":0,"base":0}` (`"ground"` / `"cliff"`)

---

## 7. Cloudflare Serverless Extension (`cloudflare/`)

For **100% free, zero-maintenance teleoperation and real-time monitoring** without a paid VPS or VPN, Kuku provides a first-class Cloudflare serverless extension linked to your Cloudflare account (**Account ID:** `767ce92674d0bd477eef696c995faf16`).

### Architecture Overview

```mermaid
flowchart LR
    subgraph KukuMega["Kuku Robot (Mega 1280)"]
        FW["Firmware 1.9.0<br/>ESP-01 Wi-Fi"]
    end

    BROKER(("MQTT Broker<br/>broker.emqx.io<br/>TCP :1883 / WSS :8084"))

    subgraph Cloudflare["Cloudflare Edge (Account: 767ce92674d0bd477eef696c995faf16)"]
        WORKER["Cloudflare Worker<br/>(kuku-controller)<br/>Telegram Bot Webhook & REST API"]
        PAGES["Cloudflare Pages<br/>(kuku-dashboard)<br/>Live HTML5 Radar & Telemetry WebApp"]
    end

    subgraph Clients["User Endpoints"]
        TG["Telegram App"]
        DASH["Browser / Mobile Phone"]
    end

    FW <-->|"TCP :1883 (kuku/<DEVICE_ID>/#)"| BROKER
    TG <-->|"Webhook"| WORKER
    WORKER -->|"MQTT over WSS :8084"| BROKER
    DASH <-->|"MQTT over WSS :8084"| BROKER
    PAGES -.->|"Serves WebApp"| DASH
```

### Components

1. **Cloudflare Worker (`cloudflare/worker/`)**:
   - Acts as a serverless Telegram Bot webhook: when you message your bot (`/on`, `fwd`, `stop`, `span`, `status`, etc.), the worker resolves the command and transmits an MQTT packet directly to `broker.emqx.io:8084` via native WebSocket.
   - Zero external npm dependencies: uses standard Web APIs (`WebSocket`, `TextEncoder`, `Uint8Array`).
   - Also provides a public REST API (`POST /api/command`, `GET /api/health`).
2. **Cloudflare Pages (`cloudflare/dashboard/`)**:
   - Real-time HTML5 web dashboard with a custom $180^\circ$ radar canvas visualizer styled with a deep teal (`#004c54`) semicircle backdrop, radial angular rays at $20^\circ$ increments ($0^\circ, 20^\circ, 40^\circ, \dots, 180^\circ$), concentric range rings (25, 50, 75, 100 cm), and glowing obstacle detection blips.
   - Zero-latency touchscreen/mouse D-Pad (`FWD`, `BACK`, `LEFT`, `RIGHT`, `STOP`) + keyboard hotkeys (WASD / Arrows / Spacebar) with instant duplicate bypass for immediate physical response.
   - **Wi-Fi Access Point (AP) Manager**: live `wifiscan` 2.4 GHz AP browser, active SSID/RSSI telemetry, EEPROM-persisted runtime AP switching (`cmd:"wifi"`), and automatic 3-strike fallback protection.
   - **Hand & Finger Gesture Control**: live webcam and mobile front/back camera tracking via MediaPipe `HandLandmarker` (`@mediapipe/tasks-vision`) supporting both **Posture (Finger Count)** and **Position (Zone)** steering schemes with temporal smoothing and lost-hand safety `stop`.
   - Live streaming sensor telemetry (synchronized every 2.5 s): Ultrasonic obstacle distance (`cm`), Front Sweep distances (`L`, `C`, `R`), Ground IR (`HW-201` D23 safe vs hole), Cliff (`TCRT5000` D28 safe vs edge), Temperature (`LM35` °C), Ambient Light (`LDR` %), active motor PWM, and Wi-Fi AP/RSSI.
   - Virtual Nokia 5110 LCD display mirroring the robot's animated facial expressions and word-wrapped speech bubbles.

### Quick Cloudflare Deployment

```bash
# 1. Authenticate with your Cloudflare account
npx wrangler login

# 2. Deploy Worker & Dashboard
# On Windows (PowerShell):
cd cloudflare
.\deploy_cloudflare.ps1

# On Linux/macOS:
cd cloudflare
bash deploy_cloudflare.sh
```

### Register Telegram Bot Webhook
```bash
curl -X POST "https://api.telegram.org/bot<YOUR_TELEGRAM_BOT_TOKEN>/setWebhook?url=https://kuku-controller.<your-subdomain>.workers.dev"
```

---

## 8. OpenClaw on VPS Integration (`~/kuku-bridge/` & `vps/`)

On the Linux VPS running **OpenClaw**, Kuku's cloud companion stack resides in `~/kuku-bridge/` and `~/.openclaw/skills/`. Both the Mega and the VPS connect to the same MQTT broker (`broker.emqx.io:1883` by default) and share the same `DEVICE_ID`.

### VPS Component Map

| Path on VPS | Role |
| :--- | :--- |
| `~/kuku-bridge/.env` | Stores `MQTT_HOST`, `MQTT_PORT`, `MQTT_USER`, `MQTT_PASSWORD`, `DEVICE_ID`, and `KUKU_ALERT_TARGET` (untracked). |
| `~/kuku-bridge/health-notify.js` | Persistent MQTT subscriber (`kuku/<DEVICE_ID>/#`) managed by `systemd --user` (`kuku-health-notify.service`). Watches `/status`, `/health`, and `/event` and posts deduplicated, rate-limited alerts to Telegram. |
| `~/kuku-bridge/sensors.js` | Unified zero-hardcoding MQTT CLI (`emotion`, `say`, `temp`, `light`, `buzz`, `alert`, `autosleep`, `ir`, `robot`, `wifiscan`, `scan`). |
| `~/kuku-bridge/kuku-robot` | Executable wrapper (`exec node sensors.js robot "$@"`) supporting `on`, `off`, `auto`, `manual`, `status`, `speed N`, `fwd`, `back`, `left`, `right`, `stop`, `scan`, `span`, `[speed N]`, `[ms N]`. |
| `~/kuku-bridge/kuku-{fwd,back,left,right,span,stop-motors,us-scan,say,emotion,wifiscan}` | Thin shell wrappers delegating directly to `kuku-robot` / `sensors.js` without hardcoded speeds or durations. |
| `~/kuku-bridge/kuku-brain` | Periodic / on-demand "thought" generator (`kuku-brain now`) publishing short thoughts to Kuku's LCD via `cmd:"say"` + matching emotions. |
| `~/.openclaw/skills/kuku-sensors/SKILL.md` | Teaches the OpenClaw agent how to query sensors, trigger chimes, and drive/pan Kuku via `sensors.js` and `kuku-robot`. |
| `~/.openclaw/skills/kuku-face/SKILL.md` | Maps OpenClaw conversational emotions and speech bubbles to `kuku/<DEVICE_ID>/command`. |

### Telegram Notification Standard & Cooldowns (`health-notify.js`)

`kuku-health-notify.service` is the **single producer** of automated Telegram status messages (OpenClaw skills are instructed never to duplicate these lines in chat):

| Trigger Source | Condition | Telegram Message | Cooldown Class |
| :--- | :--- | :--- | :--- |
| `/health` (`type:"ready"`) | First MQTT connect after MCU boot | `✅ Online fw=1.9.0 ...` (FW, reset cause, temp, RSSI) | `ready` (`10 min`) |
| `/health` (`type:"reconnected"`) | Session restored after drop | `✅ Link OK ...` | `reconnected` (`2 min`) |
| `/health` (`type:"module"`) | Sensor/ESP transitions `down` or `up` | `⚠️ Kuku: <Module> is DOWN` / `✅ Kuku: <Module> is back up` | `module` (`10 min`) |
| `/status` LWT or silence | LWT `"offline"` for `3 min`, or zero packets for `12 min` | `❌ Kuku offline` (and `✅` recovery when traffic resumes) | `offline` (`30 min`) / `back` (`2 min`) |
| `/event` (`cmd:"robot", evt:"boot"`) | `motors` = `pwm_ok` & `servo` starts with `pulse_ok` | `✅ Boot OK fw=1.9.0 motors=pwm_ok servo=pulse_ok` | `ready` (`10 min`) |
| `/event` (`cmd:"robot", evt:"boot"`) | Self-test failure | `❌ Boot FAIL fw=<fw> motors=<m> servo=<s>` | `ready` (`10 min`) |
| `/event` (`cmd:"robot"`) | `AUTO` navigation started / stopped | `✅ Robot ON (auto)` / `⏹ Robot OFF` | `robot` (`8 s`) |
| `/event` (`cmd:"robot"`) | Manual mode / drive action (`fwd`, `left`, ...) | `🕹️ Manual: ready` / `🕹️ Manual: <action>` | `robot` (`8 s`) |
| `/event` (`cmd:"robot", evt:"cliff"`) | Cliff detected in `AUTO` | `⚠️ Cliff hold (desk/open-air)` | `nav` (`60 s`) |
| `/event` (`cmd:"robot", evt:"obstacle"`) | Ultrasonic obstacle `< 22 cm` in `AUTO` | `🧱 Obstacle ~<cm>cm — scanning` | `nav` (`60 s`) |

*(High-frequency `evt:"scan"`, `span`, `drive`, `turn`, `reverse`, and `status`/`speed` ACKs return `null` in [`vps/health-notify-robotText.js`](./vps/health-notify-robotText.js) so Telegram is never flooded.)*

### Deploying / Updating the VPS Stack

From your development machine, copy [`vps/`](./vps) to the VPS and run [`vps/deploy_vps.sh`](./vps/deploy_vps.sh). The script backs up existing files to `/tmp/kuku-bridge-backup-<timestamp>/`, updates `health-notify.js`, `sensors.js`, `kuku-robot`, and `SKILL.md` idempotently, and restarts the user service:

```bash
scp -r vps user@<VPS_HOST>:/tmp/kuku-vps
ssh user@<VPS_HOST> "bash /tmp/kuku-vps/deploy_vps.sh"
```

Useful commands on the VPS:

```bash
# Check service health and live MQTT/Telegram logs
systemctl --user status kuku-health-notify.service
journalctl --user -u kuku-health-notify.service -f

# Test robot & sensor commands directly from the VPS shell
~/kuku-bridge/kuku-robot status
~/kuku-bridge/kuku-robot span
~/kuku-bridge/kuku-robot fwd speed 255 ms 2500
~/kuku-bridge/kuku-robot off
node ~/kuku-bridge/sensors.js temp
node ~/kuku-bridge/sensors.js health
```

---

## 9. MQTTX (`mqttx.app`) Complete Setup & Testing Guide

[**MQTTX**](https://mqttx.app) (Desktop app or browser-based [**MQTTX Web Client**](https://mqttx.app/web-client)) provides a real-time dashboard to watch all Kuku telemetry/events and send interactive commands from any laptop or phone.

### Step 1: Connection Settings

| Field | MQTTX Web (`https://mqttx.app/web-client`) | MQTTX Desktop App |
| :--- | :--- | :--- |
| **Name** | `Kuku Mega` | `Kuku Mega` |
| **Client ID** | `mqttx_web_<random>` *(keep random suffix!)* | `mqttx_desk_<random>` *(keep random suffix!)* |
| **Protocol** | **`wss://`** *(required by HTTPS browsers)* | **`mqtt://`** *(or `wss://`)* |
| **Host** | `broker.emqx.io` | `broker.emqx.io` |
| **Port** | **`8084`** | **`1883`** *(or `8084` if using `wss://`)* |
| **Path** | **`/mqtt`** | *(n/a for `mqtt://`; `/mqtt` for `wss://`)* |
| **SSL / TLS** | **ON** (`CA signed server`) | **OFF** for `:1883` (`ON` for `:8084`) |
| **Username / Password** | *(leave blank for `broker.emqx.io`)* | *(leave blank for `broker.emqx.io`)* |
| **MQTT Version** | `3.1.1` (or `5.0`) | `3.1.1` (or `5.0`) |

> [!WARNING]
> **Three Rules to Avoid Common MQTTX Pitfalls**
> 1. **Never set MQTTX `Client ID` to `DEVICE_ID` or `kuku-mcu-...`**, or the broker will disconnect your Mega with `Code 142 (Session taken over)`.
> 2. **Always uncheck `Retain` (`Retain = OFF`) and use `QoS 0`** when publishing to `kuku/<DEVICE_ID>/command`. If you accidentally publish a retained command, clear it immediately by publishing an **empty payload** (`""`) to `kuku/<DEVICE_ID>/command` with `Retain = ON`, then turn `Retain = OFF` again.
> 3. **Duplicate Filter (`3 s`) & Size Cap (`224 B`)**: Firmware drops byte-identical command payloads repeated within `3000 ms` (`CMD_DEDUPE_MS`) and rejects payloads over `224` bytes (`CMD_MAX_BYTES`). Wait 3 seconds or increment `"id"` when clicking Send repeatedly.

### Step 2: Subscribe to All Device Traffic

Click **+ New Subscription** and add:

- **Topic:** `kuku/<DEVICE_ID>/#` *(replace `<DEVICE_ID>` with your `DEVICE_ID` from `KukuMega/secrets.h`)*
- **QoS:** `0`

Immediately upon subscribing, the broker will deliver up to 3 **retained** messages proving Kuku's current state:
1. `kuku/<DEVICE_ID>/status` → `{"v":1,"id":"...","status":"online"}`
2. `kuku/<DEVICE_ID>/telemetry` → latest `tempC`, `lightPct`, and `ir` readings
3. `kuku/<DEVICE_ID>/health` → latest `ready` or `reconnected` full health report

### Step 3: Ready-to-Paste Test Payloads

Set the **Publish Topic** in the bottom bar to `kuku/<DEVICE_ID>/command` (`QoS 0`, `Retain OFF`):

```json
{"v":1,"id":"mx-1","emotion":"happy","ttl":20}
```
```json
{"v":1,"id":"mx-2","cmd":"say","text":"Hi from MQTTX!|Systems nominal","secs":15}
```
```json
{"v":1,"id":"mx-3","cmd":"robot"}
```
```json
{"v":1,"id":"mx-4","cmd":"robot","mode":"manual","action":"span"}
```
```json
{"v":1,"id":"mx-5","cmd":"robot","mode":"manual","action":"fwd","speed":255,"ms":2500}
```
```json
{"v":1,"id":"mx-6","cmd":"robot","mode":"manual","action":"left","speed":220,"ms":800}
```
```json
{"v":1,"id":"mx-7","cmd":"robot","mode":"manual","action":"stop"}
```
```json
{"v":1,"id":"mx-8","cmd":"robot","on":true,"mode":"auto"}
```
```json
{"v":1,"id":"mx-9","cmd":"robot","on":false,"mode":"off"}
```
```json
{"v":1,"id":"mx-10","cmd":"buzz","freq":2200,"ms":180}
```
```json
{"v":1,"id":"mx-11","cmd":"temp"}
```
```json
{"v":1,"id":"mx-12","cmd":"health"}
```
```json
{"v":1,"id":"mx-13","cmd":"wifiscan"}
```

---

## 10. Host CLI, TypeScript Bridge & Optional LAN Broker (`bridge/`)

### Setup

```powershell
cd bridge
Copy-Item .env.example .env   # Edit .env so DEVICE_ID and MQTT_HOST match KukuMega/secrets.h
npm install
```

### Unified Host CLI (`send.js`)

```powershell
# Faces & speech bubble
node send.js happy 30
node send.js say "Ready to roll|Kuku v1.9.0" 12

# Robot modes, timed moves & 180-deg ultrasonic pan
node send.js robot status
node send.js robot span
node send.js robot scan
node send.js robot speed 240
node send.js robot fwd speed 255 ms 1800
node send.js robot left speed 220 ms 900
node send.js robot stop
node send.js robot auto
node send.js robot off

# Sensors, buzzer, EEPROM settings & RF/Wi-Fi diagnostics
node send.js temp
node send.js light
node send.js buzz 2400 200
node send.js alert 36
node send.js autosleep on 12
node send.js ir status
node send.js health
node send.js wifiscan

# Live stream of kuku/<DEVICE_ID>/# (status, event, telemetry, health)
node send.js watch
```

### Programmatic TypeScript Bridge (`bridge.ts`) & LAN Tools

- **Type-check**: `npm run typecheck`
- **Emotion cycle demo**: `npm run demo`
- **Exported API** in [`bridge/bridge.ts`](./bridge/bridge.ts): `publishEmotion(emotion, ttl?)`, `publishSay(text, secs?)`, `publishRobot({ on, mode, action, speed, ms })`, `publishCommand(cmd)`, and `handleKukuEmotion(rawEmotion, ttl?)`.
- **Optional LAN Aedes Broker**: `npm run broker` (listens on `MQTT_BIND:MQTT_PORT`, default `0.0.0.0:1883`).
- **Optional LAN↔Cloud Forwarder**: Set `MQTT_CLOUD_URL=mqtt://<VPS_HOST>:1883` in `bridge/.env` and run `npm run lan-cloud`.

---

## 11. Building, Flashing & USB Serial Desk Console

### Required Arduino Libraries

Install via Arduino IDE Library Manager or `arduino-cli lib install`:
- `Adafruit GFX Library`
- `Adafruit PCD8544 Nokia 5110 LCD library`
- `PubSubClient`
- `Adafruit Motor Shield library` (`AFMotor` v1)
- *(Optional)* `RF24` (only if `SCANNER_ENABLED` is set to `1` in `config.h`)
- *(Optional)* `DFRobotDFPlayerMini` (only if `VOICE_ENABLED` is set to `1` in `config.h`)

### Configure Credentials & Flash Firmware

1. Copy [`KukuMega/secrets.example.h`](./KukuMega/secrets.example.h) to `KukuMega/secrets.h` and fill in `WIFI_SSID`, `WIFI_PASSWORD`, `MQTT_HOST`, `MQTT_PORT`, `DEVICE_ID`, and `MQTT_CLIENT_ID`.
2. Compile and upload for **Arduino Mega 1280** (`arduino:avr:mega:cpu=atmega1280`):

```powershell
# Compile only
.\tools\arduino-cli.exe compile --fqbn arduino:avr:mega:cpu=atmega1280 KukuMega

# Compile & upload (replace COM5 with your Mega's serial port; close Serial Monitor first!)
.\tools\arduino-cli.exe compile -u -p COM5 --fqbn arduino:avr:mega:cpu=atmega1280 KukuMega
```

*(In Arduino IDE: select **Tools → Board → Arduino Mega or Mega 2560** and **Tools → Processor → ATmega1280**.)*

### Interactive USB Serial Desk Console (`115200` baud, Newline / Both NL & CR)

When `DEBUG_ENABLED` is `1` in [`KukuMega/config.h`](./KukuMega/config.h), you can test all robot and servo functions directly over USB Serial without needing Wi-Fi or MQTT:

| Serial Command | Action |
| :--- | :--- |
| `nav` | Prints current `mode`, `en`, `st` state char, ultrasonic `cm`, and `irCliff` state. |
| `span` *(or `servo`)* | Reclaims Timer2 and performs one safe (`Right 0° -> Left 180° -> Center 90° FRONT`) ultrasonic sweep on `SERV_2` (`D9`). |
| `center` *(or `front`)* | Actively aligns and locks the servo horn straight ahead at `90°` FRONT (`1500 µs`). |
| `burst <cw\|ccw> [deg] [us]` | Calibrates relative continuous servo rotation by degree steps without resetting the absolute reference. |
| `mtest` *(or `motors`)* | Runs a 4-way bench motor test (`fwd -> back -> left -> right` at full PWM, ignoring cliff) then stops. |
| `fwd` / `back` / `left` / `right` | Executes a timed `1.8 s` manual move at full kick-PWM (`benchIgnoreCliff_ = true`). |
| `stop` | Immediately halts motors and clears manual move timer. |
| `scan` | Stops motors and runs an L/R/C ultrasonic look-around scan. |
| `speed <0..255>` | Sets default motor PWM speed (e.g. `speed 220`). |
| `manual` / `auto` / `off` | Switches `RobotNav` mode (`robot 1` = `auto`, `robot 0` = `off`). |

---

## 12. Standalone Hardware Diagnostics (`diagnostics/`)

Each sketch in [`diagnostics/`](./diagnostics) compiles standalone in Arduino IDE or with `arduino-cli` (and automatically picks up [`KukuMega/config.h`](./KukuMega/config.h) / `secrets.h` if `--build-property "compiler.cpp.extra_flags=-I<path>/KukuMega"` is passed):

| Sketch | What It Isolates & Verifies |
| :--- | :--- |
| [`MegaESP_Diagnostic`](./diagnostics/MegaESP_Diagnostic/MegaESP_Diagnostic.ino) | Tests `Serial2` (`D16/D17`) ESP-01 communication at `115200` (auto-healing `9600` modules via `AT+UART_DEF`), checks `AT+GMR` & `AT+CWLAP`, and drops into live AT passthrough. |
| [`EspNetProbe`](./diagnostics/EspNetProbe/EspNetProbe.ino) | Joins Wi-Fi, extracts `ESP_GATEWAY` from `AT+CIPSTA?`, and tests raw TCP `AT+CIPSTART` to `MQTT_HOST:MQTT_PORT`, `broker.emqx.io:1883`, gateway `:80`, and `1.1.1.1:443`. |
| [`ServoPulseTest`](./diagnostics/ServoPulseTest/ServoPulseTest.ino) | Runs a 10-frame Timer1 electrical scope test on `SERV_2` (`D9`) and `SER1` (`D10`), followed by bounded `150° / 90° / 30°` 50 Hz pulse verification. |
| [`MotorOnlyTest`](./diagnostics/MotorOnlyTest/MotorOnlyTest.ino) | Drives L293D terminals `M2`, `M3`, `M4`, and `M1` individually at `976 Hz` Fast PWM while dumping `MOTORENABLE`, `OCR1A`, and `OCR3C`. |
| [`LM35_Buzzer_Test`](./diagnostics/LM35_Buzzer_Test/LM35_Buzzer_Test.ino) | Exercises the `D22` passive buzzer (`2000 Hz` / `1000 Hz` + Timer2 reclaim) and cross-checks `A0` LM35 readings under `DEFAULT` (5V) vs `INTERNAL1V1` (1.1V). |
| [`LDR_Diag`](./diagnostics/LDR_Diag/LDR_Diag.ino) | Streams `A0..A3` raw ADC values for 30 s, then profiles `DEFAULT <-> INTERNAL1V1` reference switching settle times. |
| [`NRF_Diag`](./diagnostics/NRF_Diag/NRF_Diag.ino) | Verifies SPI connection to an optional `NRF24L01+` (`D48/D49`) and prints ASCII histograms of 2.4 GHz channel hits. |

> **Remember:** Uploading any diagnostic sketch replaces `KukuMega` in Flash—re-upload [`KukuMega/KukuMega.ino`](./KukuMega/KukuMega.ino) afterward to restore full robot firmware.

---

## 13. Troubleshooting

| Symptom | Root Cause | Solution |
| :--- | :--- | :--- |
| **MQTTX or Mega disconnects with `Session taken over (Code: 142)`** | Two clients connected to the broker with the same MQTT `Client ID`. | Keep `MQTT_CLIENT_ID` (`kuku-mcu-...`) exclusive to `KukuMega/secrets.h`; use unique IDs (`mqttx_...`, `kuku-cli-...`) everywhere else. |
| **Servo horn does not move on `span` even though boot reports `"servo":"pulse_ok"`** | MCU `D9` pulses passed electrical scope (`10/10`), so signal is good, but servo is plugged into `SER1` (`D10`) or lacks 5V current / common ground. | Plug servo into shield **`SERV_2` (`Mega D9`)**, power red wire from solid `5V` (`MB102 5V`), and tie brown/black to **common `GND`**. |
| **Boot reports `"motors":"pwm_ok"` (`OCR1A/OCR3C >= 220`, `OE=0`) but wheels stay still** | ATmega1280 timers and L293D `/OE` are working, so motor supply path is open. | Connect charged `4×AA` pack to shield **`EXT_PWR`**, keep shield **`PWR` jumper OFF**, verify common `GND` and `M1`/`M2` terminal screws. |
| **Robot in `AUTO` backs up once and stays stopped (`st="H"`, `Cliff hold`)** | Robot is lifted on a desk/stand (`D23` HW-201 HIGH or `D28` TCRT5000 LOW = no floor reflection). | Place chassis on a light/reflective floor for `AUTO`, or use `MANUAL` actions (`fwd`, `back`, `left`, `right`) for bench testing. |
| **Repeated click on Send in MQTTX is ignored (`[MSG] Duplicate dropped`)** | `isDuplicateCmd()` drops identical payloads arriving within `3000 ms` (`CMD_DEDUPE_MS`). | Wait 3 seconds between identical test clicks or change the `"id"` field. |
| **Mega executes an old command every time it boots/reconnects** | A client published to `kuku/<DEVICE_ID>/command` with `Retain = true`. | Publish an empty message (`""`) to `kuku/<DEVICE_ID>/command` with `Retain = true` once to wipe the retained slot, then keep `Retain = false`. |
| **ESP-01 prints `WARN: no AT response` or resets during Wi-Fi join** | Insufficient 3.3V current spike handling or swapped `TX2/RX2`. | Power ESP-01 from `MB102 3.3V` with `220 µF` cap across `VCC/GND`, `10 kΩ` pull-ups on `CH_PD/RST/GPIO0/GPIO2`, `D16 -> 1k/2.2k -> ESP RX`, `ESP TX -> D17`. |
| **Nokia 5110 LCD is blank or solid black** | Contrast mismatch or missing 3.3V logic dividers on `D30..D34`. | Tune `LCD_CONTRAST` (`45..65`, default `55`) in `KukuMega/config.h` and verify `1 kΩ / 2.2 kΩ` dividers + `MB102 3.3V` `VCC`. |
