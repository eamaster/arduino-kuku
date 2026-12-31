// =====================================================================
// cloudflare/worker/src/commands.js
// Unified command resolver & Help text for Kuku Robot
// Consistent with vps/kuku-direct-control & KukuMega CommandParser.
// =====================================================================

export const LCD_MAX_CHARS = 48;
export const LCD_LINES = 3;
export const LCD_COLS = 14;
export const VALID_EMOTIONS = [
  "happy",
  "sad",
  "thinking",
  "angry",
  "surprised",
  "sleeping",
  "neutral"
];

/**
 * Sanitizes text for Kuku's physical Nokia 5110 LCD (3 lines x 14 cols, max 48 ASCII chars).
 * Matches DisplayRenderer::say() in KukuMega/DisplayRenderer.h.
 *
 * @param {string} raw
 * @param {number} [maxLen=48]
 * @returns {string}
 */
export function sanitizeLcdText(raw, maxLen = LCD_MAX_CHARS) {
  if (!raw) return "";
  let s = String(raw)
    .replace(/\\n/g, "|")
    .replace(/\r?\n/g, "|")
    // Keep printable ASCII 0x20..0x7E only
    .replace(/[^\x20-\x7e]/g, " ")
    // Collapse repeated spaces around pipes and duplicate pipes
    .replace(/[ \t]*\|[ \t]*/g, "|")
    .replace(/\|{2,}/g, "|")
    .replace(/ {2,}/g, " ")
    .replace(/^\|+|\|+$/g, "")
    .trim();
  if (s.length > maxLen) {
    // Prefer cutting cleanly at word/pipe boundary
    const cut = s.slice(0, maxLen);
    const lastSep = Math.max(cut.lastIndexOf(" "), cut.lastIndexOf("|"));
    s = (lastSep > Math.floor(maxLen * 0.6) ? cut.slice(0, lastSep) : cut)
      .replace(/[|\s]+$/g, "")
      .trim();
  }
  return s;
}

export const HELP_TEXT =
  "🤖 *Kuku Robot Cloud Controller*\n" +
  "Hosted on Cloudflare Edge Serverless\n\n" +
  "🔹 *Power & Modes:*\n" +
  "• `robot on` or `/on` — Power ON in AUTO navigation (obstacle & cliff avoidance)\n" +
  "• `robot off` or `/off` — Power OFF (stops all motors)\n" +
  "• `manual` or `/manual` — Switch to Manual Steering mode\n" +
  "• `speed <0-255>` — Set motor speed / PWM (e.g. `speed 255`)\n\n" +
  "🔹 *Manual Driving:*\n" +
  "• `fwd` or `/fwd [ms]` — Drive forward (e.g. `fwd 1000`)\n" +
  "• `back` or `/back [ms]` — Reverse backward (e.g. `back 1000`)\n" +
  "• `left` or `/left [ms]` — Turn left (e.g. `left 600`)\n" +
  "• `right` or `/right [ms]` — Turn right (e.g. `right 600`)\n" +
  "• `stop` or `/stop` — Stop motors immediately\n\n" +
  "🔹 *Ultrasonic Servo:*\n" +
  "• `center` or `/center` — Lock US servo forward (90°)\n" +
  "• `span` or `scan` or `/scan` — 180° smooth front radar sweep (0° to 180°)\n\n" +
  "🔹 *Expressions & Speech:*\n" +
  "• `say <text>` — Show speech bubble on Nokia 5110 LCD\n" +
  "• `happy`, `sad`, `thinking`, `angry`, `surprised`, `sleeping`, `neutral` — Set face emotion\n\n" +
  "🔹 *Telemetry & Status:*\n" +
  "• `status` or `/status` — Read obstacle distance, cliff IR & drive status\n" +
  "• `temp` — Sample calibrated LM35 temperature & light\n" +
  "• `caltemp <C>` — Calibrate LM35 offset to actual thermometer °C (e.g. `caltemp 24.0`)\n" +
  "• `temp offset <C>` — Set explicit LM35 offset °C (e.g. `temp offset -4.5`)\n" +
  "• `temp reset` — Reset LM35 calibration offset to 0.0°C\n\n" +
  "🔹 *Wi-Fi Access Point:*\n" +
  "• `wifiscan` — Scan nearby 2.4 GHz Wi-Fi APs\n" +
  "• `wifi <ssid> [password]` — Switch robot AP (or `wifi reset` for default)";

export function normalizeInput(raw) {
  if (!raw) return "";
  let s = String(raw).trim().toLowerCase();
  // Strip Telegram bot mentions (e.g. @Hesamagentbot)
  s = s.replace(/@\w+/g, "").trim();
  // Strip leading slash
  if (s.startsWith("/")) s = s.slice(1).trim();
  // Strip trailing punctuation except standalone "?"
  if (s !== "?") {
    s = s.replace(/[!?.,;:]+$/g, "").trim();
  }
  // Collapse whitespace
  s = s.replace(/\s+/g, " ");
  return s;
}

/**
 * Resolves a natural-language or slash command into an MQTT JSON payload.
 *
 * @param {string} text - Raw input string
 * @returns {{ payload: object|null, replyText: string, isHelp?: boolean }}
 */
export function resolveCommand(text) {
  const s = normalizeInput(text);
  if (!s) return { payload: null, replyText: "" };

  // 1. Help
  if (
    s === "help" ||
    s === "robot help" ||
    s === "robot_help" ||
    s === "robot" ||
    s === "start" ||
    s === "menu" ||
    s === "commands" ||
    s === "?"
  ) {
    return { payload: null, replyText: HELP_TEXT, isHelp: true };
  }

  // 2. Speed Command
  const spdMatch = s.match(/^(?:set )?(?:speed|spd)\s+(\d+)$/);
  if (spdMatch) {
    const val = Math.max(0, Math.min(255, parseInt(spdMatch[1], 10)));
    return {
      payload: { v: 1, cmd: "robot", speed: val },
      replyText: `⚡ Motor speed set to ${val}/255`
    };
  }

  // 3. Power ON / AUTO
  if (
    s === "robot on" ||
    s === "robot_on" ||
    s === "on" ||
    s === "turn on robot" ||
    s === "turn robot on" ||
    s === "turn on" ||
    s === "switch on robot" ||
    s === "start robot" ||
    s === "auto" ||
    s === "auto mode" ||
    s === "mode auto" ||
    s === "autonomous"
  ) {
    return {
      payload: { v: 1, cmd: "robot", on: true, mode: "auto" },
      replyText: "🚀 Kuku powered ON in AUTO Mode (Radar & Cliff active)"
    };
  }

  // 4. Power OFF
  if (
    s === "robot off" ||
    s === "robot_off" ||
    s === "off" ||
    s === "turn off robot" ||
    s === "turn robot off" ||
    s === "turn off" ||
    s === "switch off robot" ||
    s === "stop robot" ||
    s === "shutdown robot"
  ) {
    return {
      payload: { v: 1, cmd: "robot", on: false, mode: "off" },
      replyText: "🛑 Kuku powered OFF (Motors stopped, Standby mode)"
    };
  }

  // 5. Manual Mode
  if (s === "manual" || s === "robot manual" || s === "manual mode" || s === "mode manual") {
    return {
      payload: { v: 1, cmd: "robot", mode: "manual" },
      replyText: "🎮 Switched to MANUAL mode (steer via fwd/back/left/right/stop)"
    };
  }

  // 6. Motion: Forward
  const fwdMatch = s.match(/^(?:fwd|forward|forwards|go|drive forward|move forward|ahead|straight)(?:\s+(\d+))?$/);
  if (fwdMatch) {
    const ms = fwdMatch[1] ? Math.min(60000, parseInt(fwdMatch[1], 10)) : 1000;
    return {
      payload: { v: 1, cmd: "robot", mode: "manual", action: "fwd", ms },
      replyText: `⬆️ Driving FORWARD (${ms}ms)`
    };
  }

  // 7. Motion: Backward
  const backMatch = s.match(/^(?:back|backward|backwards|reverse|go back|move back)(?:\s+(\d+))?$/);
  if (backMatch) {
    const ms = backMatch[1] ? Math.min(60000, parseInt(backMatch[1], 10)) : 1000;
    return {
      payload: { v: 1, cmd: "robot", mode: "manual", action: "back", ms },
      replyText: `⬇️ Reversing BACKWARD (${ms}ms)`
    };
  }

  // 8. Motion: Left
  const leftMatch = s.match(/^(?:left|turn left|go left|pivot left)(?:\s+(\d+))?$/);
  if (leftMatch) {
    const ms = leftMatch[1] ? Math.min(60000, parseInt(leftMatch[1], 10)) : 600;
    return {
      payload: { v: 1, cmd: "robot", mode: "manual", action: "left", ms },
      replyText: `⬅️ Turning LEFT (${ms}ms)`
    };
  }

  // 9. Motion: Right
  const rightMatch = s.match(/^(?:right|turn right|go right|pivot right)(?:\s+(\d+))?$/);
  if (rightMatch) {
    const ms = rightMatch[1] ? Math.min(60000, parseInt(rightMatch[1], 10)) : 600;
    return {
      payload: { v: 1, cmd: "robot", mode: "manual", action: "right", ms },
      replyText: `➡️ Turning RIGHT (${ms}ms)`
    };
  }

  // 10. Motion: Stop
  if (s === "stop" || s === "stop motors" || s === "halt" || s === "brake" || s === "freeze") {
    return {
      payload: { v: 1, cmd: "robot", mode: "manual", action: "stop" },
      replyText: "🛑 STOPPING motors immediately"
    };
  }

  // 11. Servo: Center / Front (90 deg)
  if (s === "center" || s === "front" || s === "center servo" || s === "look front" || s === "look straight") {
    return {
      payload: { v: 1, cmd: "robot", action: "center" },
      replyText: "🎯 Servo centered forward (90° front)"
    };
  }

  // 12. Servo: Scan / Span (180 deg front sweep, 0 to 180 deg)
  if (s === "span" || s === "scan" || s === "sweep" || s === "pan" || s === "look around") {
    return {
      payload: { v: 1, cmd: "robot", action: "span" },
      replyText: "📡 Initiating 180° front radar sweep (0° to 180°)"
    };
  }

  // 13. Status / Telemetry
  if (
    s === "status" ||
    s === "robot status" ||
    s === "nav" ||
    s === "state" ||
    s === "telemetry" ||
    s === "sensors" ||
    s === "info"
  ) {
    return {
      payload: { v: 1, cmd: "robot", action: "status" },
      replyText: "📊 Querying robot telemetry & navigation state..."
    };
  }

  // 13b. Temperature Query & Calibration (LM35 EEPROM-persisted offset)
  if (s === "temp" || s === "temperature" || s === "read temp") {
    return {
      payload: { v: 1, cmd: "temp" },
      replyText: "🌡️ Sampling calibrated LM35 temperature..."
    };
  }
  if (s === "temp reset" || s === "caltemp reset" || s === "reset temp" || s === "reset temperature") {
    return {
      payload: { v: 1, cmd: "temp", reset: true },
      replyText: "🌡️ Resetting LM35 temperature calibration offset to 0.0°C"
    };
  }
  const tempOffMatch = s.match(/^(?:temp|caltemp|temperature)\s+offset\s+(-?\d+(?:\.\d+)?)$/);
  if (tempOffMatch) {
    const val = Math.max(-25, Math.min(25, parseFloat(tempOffMatch[1])));
    const offsetDeci = Math.round(val * 10);
    return {
      payload: { v: 1, cmd: "temp", offsetDeci },
      replyText: `🌡️ Setting LM35 calibration offset to ${(offsetDeci / 10).toFixed(1)}°C`
    };
  }
  const tempCalMatch = s.match(/^(?:caltemp|temp\s+cal|calibrate\s+(?:temp|temperature)(?:\s+to)?)\s+(-?\d+(?:\.\d+)?)$/);
  if (tempCalMatch) {
    const val = Math.max(-10, Math.min(60, parseFloat(tempCalMatch[1])));
    const actualDeci = Math.round(val * 10);
    return {
      payload: { v: 1, cmd: "temp", actualDeci },
      replyText: `🌡️ Calibrating LM35 to actual ${(actualDeci / 10).toFixed(1)}°C (saved to EEPROM)`
    };
  }

  // 14. Wi-Fi Scan / Switch AP
  if (s === "wifiscan" || s === "wifi scan" || s === "scan wifi") {
    return {
      payload: { v: 1, cmd: "wifiscan" },
      replyText: "📶 Scanning nearby 2.4 GHz Wi-Fi Access Points..."
    };
  }
  if (s === "wifi reset") {
    return {
      payload: { v: 1, cmd: "wifi", reset: true },
      replyText: "🔄 Resetting Kuku Wi-Fi AP to default fallback"
    };
  }
  if (s.startsWith("wifi ")) {
    const rawTrimmed = String(text).replace(/@\w+/g, "").trim().replace(/^\//, "").trim();
    const rest = rawTrimmed.slice(4).trim();
    let ssid = "";
    let pass = "";
    const quoted = rest.match(/^"([^"]{1,32})"(?:\s+"([^"]{0,64})"|\s+(\S{0,64}))?$/);
    if (quoted) {
      ssid = quoted[1];
      pass = quoted[2] ?? quoted[3] ?? "";
    } else {
      const parts = rest.split(/\s+/);
      ssid = (parts[0] || "").slice(0, 32);
      pass = parts.slice(1).join(" ").slice(0, 64);
    }
    if (ssid) {
      return {
        payload: { v: 1, cmd: "wifi", ssid, pass },
        replyText: `📶 Switching robot Wi-Fi AP to *${ssid}* (auto-fallback active)`
      };
    }
  }

  // 15. Say (Speech Bubble)
  if (s.startsWith("say ")) {
    const rawTrimmed = String(text).replace(/@\w+/g, "").trim().replace(/^\//, "").trim();
    const bubble = sanitizeLcdText(rawTrimmed.slice(4).trim(), LCD_MAX_CHARS);
    if (!bubble) return { payload: null, replyText: "" };
    return {
      payload: { v: 1, cmd: "say", text: bubble, secs: 8 },
      replyText: `💬 Showing speech bubble: "${bubble}"`
    };
  }

  // 16. Emotions
  if (VALID_EMOTIONS.includes(s)) {
    return {
      payload: { v: 1, emotion: s, ttl: 5 },
      replyText: `😊 Setting face emotion to: *${s}*`
    };
  }

  return { payload: null, replyText: "" };
}

