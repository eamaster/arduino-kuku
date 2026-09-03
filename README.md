# Kuku Mega 1280 Wi-Fi Emotion Display

An autonomous, networked emotion display for Kuku powered by an **Arduino Mega 1280**, a **Nokia 5110 (PCD8544) 84×48 LCD**, and an **ESP-01 (ESP8266) Wi-Fi modem** running ESP-AT firmware.

Designed to operate completely standalone (without tethering to a PC) and integrate seamlessly with **OpenClaw** over **MQTT**.

---

## Table of Contents

1. [System Architecture](#system-architecture)
2. [Hardware Specifications & Pinout](#hardware-specifications--pinout)
   - [Power Supply Architecture](#power-supply-architecture)
   - [ESP-01 Wiring & Logic Shifting](#esp-01-wiring--logic-shifting)
   - [Nokia 5110 LCD Wiring](#nokia-5110-lcd-wiring)
   - [Resistor Divider Reference](#resistor-divider-reference)
3. [Project Directory Structure](#project-directory-structure)
4. [Security & Secrets Management (Private Repo Rules)](#security--secrets-management-private-repo-rules)
5. [Firmware Architecture (KukuMega)](#firmware-architecture-kukumega)
   - [Component Breakdown](#component-breakdown)
   - [Memory & SRAM Optimization](#memory--sram-optimization)
   - [Custom AT Streaming Parser](#custom-at-streaming-parser)
6. [MQTT API & Communication Contract](#mqtt-api--communication-contract)
   - [Topic Structure](#topic-structure)
   - [Command Payload Specification](#command-payload-specification)
   - [Status & Telemetry Specification](#status--telemetry-specification)
   - [Acknowledgment Event Specification](#acknowledgment-event-specification)
7. [Getting Started & Development Setup](#getting-started--development-setup)
   - [Prerequisites & Libraries](#prerequisites--libraries)
   - [Configuration Setup](#configuration-setup)
   - [Compiling & Uploading](#compiling--uploading)
8. [Testing & Diagnostics](#testing--diagnostics)
   - [Running Hardware Diagnostics](#running-hardware-diagnostics)
   - [Testing via the Node.js Bridge](#testing-via-the-nodejs-bridge)
9. [OpenClaw Integration Boundary](#openclaw-integration-boundary)
10. [Troubleshooting & Gotchas](#troubleshooting--gotchas)

---

## System Architecture

```
┌─────────────────────────────────────────────────────────┐
│                    SERVER / HOST                        │
│                                                         │
│   ┌──────────────┐         ┌────────────────────────┐   │
│   │   OpenClaw   │ ──────> │    Node.js Bridge      │   │
│   │ (Agent Core) │ (Event) │  (bridge/bridge.ts)    │   │
│   └──────────────┘         └───────────┬────────────┘   │
└────────────────────────────────────────┼────────────────┘
                                         │ MQTT Publish (JSON)
                                         ▼
                             ┌───────────────────────┐
                             │      MQTT Broker      │
                             │ (broker.emqx.io:1883) │
                             └───────────┬───────────┘
                                         │ 2.4 GHz Wi-Fi
                                         ▼
┌─────────────────────────────────────────────────────────┐
│                   EMBEDDED HARDWARE                     │
│                                                         │
│   ┌─────────────────────────────────────────────────┐   │
│   │ ESP-01 (ESP8266) Wi-Fi Modem                   │   │
│   │ Firmware: Factory ESP-AT @ 115200 Baud          │   │
│   └────────────────────────┬────────────────────────┘   │
│                            │ Hardware UART (Serial2)    │
│                            │ TX2 (D16) / RX2 (D17)      │
│                            ▼                            │
│   ┌─────────────────────────────────────────────────┐   │
│   │ Arduino Mega 1280 (ATmega1280 @ 16 MHz)         │   │
│   │ - Runs PubSubClient MQTT client                │   │
│   │ - Custom streaming +IPD socket parser           │   │
│   │ - State machine & TTL expiry logic              │   │
│   │ - PCD8544 graphics engine                       │   │
│   └────────────────────────┬────────────────────────┘   │
│                            │ 5V -> 3.3V Dividers        │
│                            │ Pins 22, 23, 24, 25, 26    │
│                            ▼                            │
│   ┌─────────────────────────────────────────────────┐   │
│   │ Nokia 5110 / PCD8544 Graphic LCD (84×48 px)     │   │
│   │ Displays Kuku expressions & connection dot      │   │
│   └─────────────────────────────────────────────────┘   │
└─────────────────────────────────────────────────────────┘
```

> **Key Architectural Principle:** The Arduino Mega 1280 is the MQTT client and display controller. The ESP-01 is **strictly an AT command Wi-Fi/TCP modem**. OpenClaw does not talk directly to the ESP; communication is bridged over MQTT.

---

## Hardware Specifications & Pinout

### Power Supply Architecture
The device is engineered for fully autonomous, standalone operation without an attached computer.

1. **Mega 1280 Supply**:
   - Power via barrel jack with a regulated **7V to 9V center-positive DC power supply**, or via dedicated 5V regulated USB power adapter.
   - Do **NOT** power the ESP-01 or LCD backlight directly from the Mega's onboard 3.3V pin (the onboard regulator cannot supply the 250mA+ peak spikes during Wi-Fi transmission).
2. **MB102 Breadboard Power Module**:
   - Set MB102 output jumper strictly to **3.3V**.
   - Powers **only** the ESP-01 VCC and PCD8544 LCD VCC.
   - **Never connect MB102 +5V to Mega 5V, Mega VIN, ESP, or LCD.**
3. **Common Ground**:
   - Mega GND, MB102 GND, ESP-01 GND, and LCD GND **must all be bonded together**.

---

### ESP-01 Wiring & Logic Shifting

| ESP-01 Pin | Connected To | Signal Description / Level |
|---|---|---|
| **VCC** | MB102 **3.3V** | Dedicated 3.3V power rail (requires 100µF–470µF cap across VCC/GND) |
| **GND** | **Common GND** | Ground reference |
| **CH_PD / EN** | **3.3V** via 10kΩ resistor | Chip enable (Must be pulled HIGH for operation) |
| **RST** | **3.3V** via 10kΩ resistor | Reset pin (Must be pulled HIGH; active LOW) |
| **GPIO0** | **3.3V** via 10kΩ resistor | Normal runtime boot mode (Must be HIGH on power-on) |
| **GPIO2** | **3.3V** via 10kΩ resistor | Normal runtime boot mode (Must be HIGH on power-on) |
| **TXD** | **Mega Pin 17 (RX2)** | Direct connection (ESP 3.3V logic is safely read by Mega 5V TTL) |
| **RXD** | **Divider Node** | Driven by Mega Pin 16 (TX2) through 5V-to-3.3V resistor divider |

```
Mega D16 (TX2) ────[ 1.0 kΩ ]────┬────> ESP-01 RXD
                                 │
                            [ 2.2 kΩ ]
                                 │
                            Common GND
```

> **Decoupling Capacitor:** Place a **220µF electrolytic capacitor** (100µF to 470µF acceptable) directly across the ESP-01 3.3V and GND pins on the breadboard to buffer Wi-Fi transmit bursts.

---

### Nokia 5110 LCD Wiring

The PCD8544 controller operates strictly on 3.3V CMOS logic. Every control line originating from the 5V Mega passes through an independent voltage divider:

| LCD Pin | Mega Pin | Logic Shifter | Notes |
|---|---|---|---|
| **RST** | **Mega D22** | 1kΩ / 2.2kΩ Divider | Display Reset |
| **CE / CS** | **Mega D23** | 1kΩ / 2.2kΩ Divider | Chip Enable / Slave Select |
| **DC** | **Mega D24** | 1kΩ / 2.2kΩ Divider | Data / Command Select |
| **DIN** | **Mega D25** | 1kΩ / 2.2kΩ Divider | SPI Serial Data Input |
| **CLK** | **Mega D26** | 1kΩ / 2.2kΩ Divider | SPI Serial Clock |
| **VCC** | MB102 3.3V | None | 3.3V Power |
| **GND** | Common GND | None | Ground |
| **LIGHT** | MB102 3.3V | 330Ω Series Resistor | Backlight (omit to keep backlight OFF) |

Constructor ordering (Adafruit PCD8544):
```cpp
Adafruit_PCD8544 lcd(26, 25, 24, 23, 22); // CLK, DIN, DC, CE, RST
```

---

### Resistor Divider Reference

For each 5V line (Mega D16, D22, D23, D24, D25, D26):
- **$R_1$ (Input)**: 1,000 Ω (1.0 kΩ) from Mega Pin to Node.
- **$R_2$ (Ground)**: 2,200 Ω (2.2 kΩ) from Node to Common GND.
- **Output Voltage**:
  $$V_{out} = 5.0\text{V} \times \frac{2200}{1000 + 2200} \approx 3.437\text{V}$$
  *(Within safe CMOS 3.3V tolerances for both ESP8266 and PCD8544).*

---

## Project Directory Structure

```
arduino-kuku/
├── .gitignore               # Strict gitignore protecting secrets, .env, and logs
├── README.md                # Comprehensive technical documentation (this file)
│
├── KukuMega/                # Main Arduino Sketch Directory
│   ├── KukuMega.ino         # Primary sketch: setup(), loop(), MQTT event callback
│   ├── config.h             # Non-secret constants (pins, timeouts, display contrast)
│   ├── secrets.example.h    # Template header for Wi-Fi and MQTT credentials
│   ├── secrets.h            # Real credentials (UNTRACKED - DO NOT COMMIT)
│   ├── DisplayRenderer.h   # Nokia 5110 face graphics engine for 8 emotions
│   ├── CommandParser.h      # Memory-bounded, non-allocating JSON parser
│   ├── StateManager.h       # Emotion lifecycle, TTL timer, and offline transition
│   └── WiFiMqttManager.h    # ESP-AT UART driver, streaming TCP client & MQTT manager
│
├── bridge/                  # Host-Side OpenClaw Bridge
│   ├── bridge.ts            # TypeScript MQTT bridge & event subscriber
│   ├── test_emotion.js      # Quick CLI emotion test utility
│   ├── package.json         # Node.js dependencies
│   ├── .env.example         # Template environment variables
│   └── .env                 # Real MQTT credentials (UNTRACKED - DO NOT COMMIT)
│
├── MegaESP_Diagnostic.ino   # Diagnostic tool for verifying ESP-01 UART & Wi-Fi scan
└── sketch_aug20a.ino        # Baseline LCD test sketch
```

---

## Security & Secrets Management (Private Repo Rules)

When maintaining this project in git (even in private repositories), follow these rules to ensure credentials are never leaked:

1. **`secrets.h` is Ignored**:
   - `KukuMega/secrets.h` contains Wi-Fi passwords and broker credentials. It is registered in `.gitignore`.
   - Setup a new environment by copying `secrets.example.h` to `secrets.h`.
2. **`bridge/.env` is Ignored**:
   - The Node.js bridge reads its broker parameters from `.env`.
   - Setup by copying `bridge/.env.example` to `bridge/.env`.
3. **Debug Artifacts & Logs**:
   - All `serial_debug*.txt` and `*.log` files are ignored to prevent accidental tracking of internal network identifiers or diagnostic outputs.

---

## Firmware Architecture (KukuMega)

### Component Breakdown

| Class / Module | File | Responsibility |
|---|---|---|
| **`DisplayRenderer`** | `DisplayRenderer.h` | Draws eyes, mouths, and accessories for all 8 emotions using Adafruit GFX primitives. Renders connection status dot. |
| **`CommandParser`** | `CommandParser.h` | Zero-allocation C-string key/value JSON parser. Validates schema, version, emotion names, and extracts TTL. |
| **`StateManager`** | `StateManager.h` | Tracks active emotion, handles TTL expiration back to `neutral`, and triggers `offline` display after 60s of lost MQTT connection. |
| **`EspTcpClient`** | `WiFiMqttManager.h` | Subclasses Arduino `Client`. Drives the ESP-01 over UART using `AT+CIPSTART` and a custom circular buffer for `+IPD` frames. |
| **`WiFiMqttManager`** | `WiFiMqttManager.h` | Manages Wi-Fi joining (`AT+CWJAP`), MQTT connection/reconnection with exponential backoff, and topic subscriptions. |
| **Main Orchestrator** | `KukuMega.ino` | Non-blocking `loop()`, dispatches incoming commands from PubSubClient callback to parser and display. |

---

### Memory & SRAM Optimization

The ATmega1280 has **8,192 bytes of SRAM**. Uncontrolled dynamic memory allocation (`String`, dynamic JSON objects) leads to heap fragmentation and microcontroller lockups.

- **Zero Dynamic Allocation**: No `malloc`, `new`, or Arduino `String` objects are used in the loop or message processing paths.
- **Fixed Static Buffers**:
  - `EspTcpClient` ring buffer: 256 bytes.
  - Command parse buffer: 160 bytes maximum payload.
  - Display framebuffer (in Adafruit PCD8544): 504 bytes.
- **Flash Storage (`PROGMEM`)**:
  - All log literals use the `F()` macro.
  - Emotion string lookups are stored in flash memory using `const char ... PROGMEM`.
- **Resource Footprint**:
  - **Flash Usage**: ~25.3 KB (19% of 126 KB).
  - **Dynamic RAM Usage**: ~1.89 KB (23% of 8.19 KB), leaving **>6.3 KB free** for call stacks.

---

### Custom AT Streaming Parser

Standard high-level libraries like `WiFiEspAT` frequently fail on older ESP-AT firmwares due to incompatible initialization handshakes or unhandled status prompts. 

`KukuMega` implements a lightweight `EspTcpClient` that speaks raw AT directly to `Serial2`:
1. **Single Connection Mode**: Enforces `AT+CIPMUX=0`.
2. **Stream-Safe CIPSEND**: Sends `AT+CIPSEND=<len>`, waits for the `>` prompt, and transmits payload without waiting synchronously for `SEND OK`.
3. **Zero-Loss `+IPD` State Machine**:
   - Any data emitted by the ESP (`SEND OK`, `Recv x bytes`, `\r\n`) is parsed via a character-by-character state machine.
   - When `+IPD,<len>:` is encountered, it streams exactly `<len>` bytes into a 256-byte circular ring buffer.
   - Prevents incoming MQTT packets (like `CONNACK` or command frames) from being discarded during transmission cycles.

---

## MQTT API & Communication Contract

### Topic Structure
Topics are deterministically generated from `DEVICE_ID` (default: `mega1280-kuku-01`):

| Purpose | Topic Pattern | Direction | Retained | QoS |
|---|---|---|---|---|
| **Command Ingestion** | `kuku/<deviceId>/command` | Inbound (Broker -> Mega) | No | 0 |
| **Status / Telemetry** | `kuku/<deviceId>/status` | Outbound (Mega -> Broker) | **Yes** | 0 |
| **Event / ACK** | `kuku/<deviceId>/event` | Outbound (Mega -> Broker) | No | 0 |

---

### Command Payload Specification

Commands sent to `kuku/<deviceId>/command` must be compact JSON payloads (maximum 160 bytes):

```json
{
  "v": 1,
  "id": "req-1725355200",
  "emotion": "happy",
  "ttl": 30
}
```

| Field | Type | Required | Description |
|---|---|---|---|
| `v` | Integer | **Yes** | Protocol version. Must be `1`. |
| `id` | String | **Yes** | Unique request correlation identifier (max 31 chars). |
| `emotion` | String | **Yes** | One of the 8 valid emotions listed below. |
| `ttl` | Integer | No | Time-to-live in seconds. Upon expiration, display automatically reverts to `neutral`. Omit or set to `0` for persistent emotion. |

#### Supported Emotion Enums
- `neutral` — Default resting face (round eyes, flat mouth, "KUKU" label).
- `happy` — Smiling face (normal eyes, curved upward smile, "HAPPY" label).
- `sad` — Droopy eyes with eyebrows down, frown mouth, tear detail, "SAD" label.
- `angry` — Angled eyebrows down inward, flat grimace mouth, "ANGRY" label.
- `surprised` — Wide open eyes, circular open mouth, "!" label.
- `thinking` — Half-closed eyelids, side-glance, thought dots, "THINK" label.
- `sleeping` — Horizontal closed eye lines, "ZZZ" caption, "SLEEP" label.
- `offline` — Crossed "X" eyes, "OFFLINE" label (auto-triggered when connection drops >60s).

---

### Status & Telemetry Specification

Published to `kuku/<deviceId>/status` as a **retained** message:

**Online (published upon MQTT connect):**
```json
{"v":1,"id":"mega1280-kuku-01","status":"online"}
```

**Offline (configured via MQTT Last Will and Testament - LWT):**
```json
{"v":1,"id":"mega1280-kuku-01","status":"offline"}
```

---

### Acknowledgment Event Specification

Published to `kuku/<deviceId>/event` immediately following a successful state transition:

```json
{
  "v": 1,
  "id": "req-1725355200",
  "ok": true,
  "emotion": "happy"
}
```

---

## Getting Started & Development Setup

### Prerequisites & Libraries

Install the following libraries via the **Arduino IDE Library Manager** (`Ctrl+Shift+I`):
1. **Adafruit GFX Library** (by Adafruit) — version ≥ 1.11.2
2. **Adafruit PCD8544 Nokia 5110 LCD library** (by Adafruit) — version ≥ 2.0.1
3. **PubSubClient** (by Nick O'Leary) — version ≥ 2.8.0

*(Note: `WiFiEspAT` is **not** required).*

---

### Configuration Setup

1. **Firmware Configuration**:
   ```powershell
   cd KukuMega
   cp secrets.example.h secrets.h
   ```
   Open `KukuMega/secrets.h` and configure:
   ```cpp
   #define WIFI_SSID     "Your_2.4GHz_SSID"
   #define WIFI_PASSWORD "Your_WiFi_Password"
   #define MQTT_HOST     "broker.emqx.io"
   #define MQTT_PORT     1883
   #define MQTT_USER     ""
   #define MQTT_PASSWORD ""
   #define DEVICE_ID     "mega1280-kuku-01"
   ```

2. **Bridge Configuration**:
   ```powershell
   cd ../bridge
   cp .env.example .env
   npm install
   ```

---

### Compiling & Uploading

#### Option A: Using Arduino IDE
1. Open `KukuMega/KukuMega.ino`.
2. Select **Tools → Board → Arduino AVR Boards → Arduino Mega or Mega 2560**.
3. Select **Tools → Processor → ATmega1280**.
4. Select your target **Port** (e.g. `COM5`).
5. Click **Upload**.

#### Option B: Using `arduino-cli`
From the root repository directory:
```powershell
# Compile sketch
arduino-cli compile --fqbn arduino:avr:mega:cpu=atmega1280 KukuMega

# Upload sketch
arduino-cli upload --fqbn arduino:avr:mega:cpu=atmega1280 --port COM5 KukuMega
```

---

## Testing & Diagnostics

### Running Hardware Diagnostics

If you encounter wiring or modem issues:
1. Open `MegaESP_Diagnostic.ino` in the Arduino IDE.
2. Upload to the Mega.
3. Open the Serial Monitor at **115200 baud**.
4. The diagnostic will run a 6-step verification:
   - Basic AT ping at 115200 (with automatic 9600 fallback).
   - Firmware read (`AT+GMR`).
   - Wi-Fi mode inspection (`AT+CWMODE?`).
   - Station configuration (`AT+CWMODE=3`).
   - MAC address validation (`AT+CIFSR`).
   - Active Wi-Fi RF scan (`AT+CWLAP`).

---

### Testing via the Node.js Bridge

A CLI test script is provided in `bridge/test_emotion.js`. It connects to the MQTT broker, publishes a command, and waits for the Mega's ACK:

```powershell
cd bridge

# Test 1: Send 'happy' emotion permanently
node test_emotion.js happy

# Test 2: Send 'surprised' with a 10-second TTL
node test_emotion.js surprised 10

# Test 3: Send 'thinking' with a 5-second TTL
node test_emotion.js thinking 5

# Test 4: Revert to neutral
node test_emotion.js neutral
```

Expected output:
```
Connecting to mqtt://broker.emqx.io:1883...
Connected to broker!
Publishing command to kuku/mega1280-kuku-01/command: {"v":1,"id":"test-1788448803345","emotion":"happy"}
Command sent successfully!
Waiting 5 seconds for device ACK...
Subscribed to ACK topic: kuku/mega1280-kuku-01/event

>>> Received from kuku/mega1280-kuku-01/event: {"v":1,"id":"test-1788448803345","ok":true,"emotion":"happy"}
Device successfully processed the emotion command!
```

---

## OpenClaw Integration Boundary

The OpenClaw server environment interacts with Kuku strictly via MQTT events.

In your OpenClaw agent runtime, import or reference the publishing contract from `bridge/bridge.ts`:

```typescript
import { handleKukuEmotion } from "./bridge/bridge";

// Example OpenClaw emotion listener
openclaw.on("emotion_change", (event: { emotion: string; duration?: number }) => {
  // Automatically normalizes synonyms (e.g. 'joy' -> 'happy', 'sleep' -> 'sleeping')
  handleKukuEmotion(event.emotion, event.duration);
});
```

The bridge maps semantic expressions into valid firmware enums:
```typescript
const mapping: Record<string, string> = {
  "joy":       "happy",
  "anger":     "angry",
  "surprise":  "surprised",
  "sleep":     "sleeping",
  "idle":      "neutral",
  "wonder":    "thinking",
  "error":     "offline"
};
```

---

## Troubleshooting & Gotchas

| Symptom | Cause | Solution |
|---|---|---|
| **LCD displays blank screen** | Contrast setting mismatch or loose wiring. | Adjust `#define LCD_CONTRAST` in `config.h` (typical values: 45–65). Verify all 5 voltage divider grounds. |
| **LCD shows OFFLINE face** | MQTT connection has been lost for more than 60 seconds. | Verify Wi-Fi hotspot is running 2.4 GHz. Check broker reachability. Check status dot in bottom right. |
| **Connection indicator dot is hollow** | Wi-Fi connected, but MQTT is disconnected or reconnecting. | Check MQTT host/port in `secrets.h`. Verify carrier is not blocking port 1883. |
| **ESP-01 returns `busy s...` on boot** | Multiple AT commands dispatched before prior transmission finished. | Use the built-in `EspTcpClient` streaming retry handler (included in current codebase). |
| **Mega fails to upload (`Access is denied`)** | A serial monitor or background process holds `COM5`. | Close Arduino IDE Serial Monitor or terminate any background terminal listening to `COM5`. |
| **ESP-01 does not respond to AT** | Incorrect baud rate or missing CH_PD pullup. | Run `MegaESP_Diagnostic.ino` to auto-recover baud rate back to 115200. Ensure CH_PD is tied to 3.3V via 10kΩ. |
