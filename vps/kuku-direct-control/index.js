import { execFile } from "node:child_process";
import { appendFileSync } from "node:fs";

const BRIDGE = "/home/openclaw/kuku-bridge";
const LOG_FILE = "/tmp/kuku-direct-control.log";

function log(msg) {
  try {
    appendFileSync(LOG_FILE, `${new Date().toISOString()} ${msg}\n`, "utf8");
  } catch {}
}

function normalizeCmd(raw) {
  if (!raw) return "";
  let s = String(raw).trim().toLowerCase();
  // Strip telegram bot mentions (@Hesamagentbot)
  s = s.replace(/@\w+/g, "").trim();
  // Strip leading slash
  if (s.startsWith("/")) s = s.slice(1).trim();
  // Strip trailing punctuation
  s = s.replace(/[!?.,;:]+$/g, "").trim();
  // Collapse whitespace
  s = s.replace(/\s+/g, " ");
  return s;
}

const HELP_TEXT =
  "🤖 *Kuku Robot Controller*\n" +
  "Direct Hardware Fast-Path (Instant, Zero-LLM)\n\n" +
  "🔹 *Power & Modes:*\n" +
  "• `robot on` or `/on` — Turn robot ON in AUTO navigation (obstacle & cliff avoidance)\n" +
  "• `robot off` or `/off` — Turn robot OFF (stops all motors)\n" +
  "• `manual` or `/manual` — Switch to Manual Steering mode\n" +
  "• `speed <0-255>` — Set motor speed / PWM (e.g. `speed 255`)\n\n" +
  "🔹 *Manual Driving:*\n" +
  "• `fwd` or `/fwd [ms]` — Drive forward (e.g. `fwd` or `fwd 1000`)\n" +
  "• `back` or `/back [ms]` — Reverse backward (e.g. `back 1000`)\n" +
  "• `left` or `/left [ms]` — Pivot left (e.g. `left 600`)\n" +
  "• `right` or `/right [ms]` — Pivot right (e.g. `right 600`)\n" +
  "• `stop` or `/stop` — Stop motors immediately\n\n" +
  "🔹 *Ultrasonic Servo:*\n" +
  "• `center` or `/center` — Lock US servo forward (90°)\n" +
  "• `span` or `scan` or `/scan` — Slow smooth front radar sweep (45°–135°, front 90°)\n\n" +
  "🔹 *Telemetry & Status:*\n" +
  "• `status` or `/status` — Read obstacle distance, cliff IR & drive status";

function resolveRobotAction(text) {
  const s = normalizeCmd(text);
  log(`resolveRobotAction text="${text}" -> norm="${s}"`);
  if (!s) return null;

  // Speed command: speed 200 / spd 180 / set speed 220
  const spdMatch = s.match(/^(?:set )?(?:speed|spd)\s+(\d+)$/);
  if (spdMatch) {
    const val = parseInt(spdMatch[1], 10);
    return { script: `${BRIDGE}/kuku-robot`, args: ["speed", String(val)], label: `Setting speed to ${val}` };
  }

  // Power ON / Auto
  if (
    s === "robot on" ||
    s === "robot_on" ||
    s === "on" ||
    s === "turn on robot" ||
    s === "turn robot on" ||
    s === "turn on" ||
    s === "switch on robot" ||
    s === "switch robot on" ||
    s === "start robot" ||
    s === "robot start" ||
    s === "run robot" ||
    s === "auto" ||
    s === "auto mode" ||
    s === "mode auto" ||
    s === "autonomous"
  ) {
    return { script: `${BRIDGE}/kuku-robot`, args: ["on"], label: "Powering ON (AUTO mode)" };
  }

  // Power OFF
  if (
    s === "robot off" ||
    s === "robot_off" ||
    s === "off" ||
    s === "turn off robot" ||
    s === "turn robot off" ||
    s === "turn off" ||
    s === "switch off robot" ||
    s === "switch robot off" ||
    s === "stop robot" ||
    s === "robot stop" ||
    s === "shutdown robot" ||
    s === "kill robot"
  ) {
    return { script: `${BRIDGE}/kuku-robot`, args: ["off"], label: "Powering OFF (motors stopped)" };
  }

  // Manual Mode
  if (
    s === "manual" ||
    s === "robot manual" ||
    s === "manual mode" ||
    s === "mode manual"
  ) {
    return { script: `${BRIDGE}/kuku-robot`, args: ["manual"], label: "Entering MANUAL mode" };
  }

  // Motion: Forward
  const fwdMatch = s.match(/^(?:fwd|forward|forwards|go|drive forward|go forward|move forward|ahead|straight)(?:\s+(\d+))?$/);
  if (fwdMatch) {
    const ms = fwdMatch[1];
    const args = ms ? [ms] : [];
    return { script: `${BRIDGE}/kuku-fwd`, args, label: ms ? `Moving FORWARD (${ms}ms)` : "Moving FORWARD" };
  }

  // Motion: Backward
  const backMatch = s.match(/^(?:back|backward|backwards|reverse|go back|move back|drive back)(?:\s+(\d+))?$/);
  if (backMatch) {
    const ms = backMatch[1];
    const args = ms ? [ms] : [];
    return { script: `${BRIDGE}/kuku-back`, args, label: ms ? `Reversing BACKWARD (${ms}ms)` : "Reversing BACKWARD" };
  }

  // Motion: Left
  const leftMatch = s.match(/^(?:left|turn left|go left|pivot left|spin left)(?:\s+(\d+))?$/);
  if (leftMatch) {
    const ms = leftMatch[1];
    const args = ms ? [ms] : [];
    return { script: `${BRIDGE}/kuku-left`, args, label: ms ? `Turning LEFT (${ms}ms)` : "Turning LEFT" };
  }

  // Motion: Right
  const rightMatch = s.match(/^(?:right|turn right|go right|pivot right|spin right)(?:\s+(\d+))?$/);
  if (rightMatch) {
    const ms = rightMatch[1];
    const args = ms ? [ms] : [];
    return { script: `${BRIDGE}/kuku-right`, args, label: ms ? `Turning RIGHT (${ms}ms)` : "Turning RIGHT" };
  }

  // Motion: Stop
  if (
    s === "stop" ||
    s === "stop motors" ||
    s === "halt" ||
    s === "brake" ||
    s === "freeze"
  ) {
    return { script: `${BRIDGE}/kuku-stop-motors`, args: [], label: "STOPPING motors" };
  }

  // Servo: Center / Front
  if (
    s === "center" ||
    s === "front" ||
    s === "center servo" ||
    s === "servo center" ||
    s === "look front" ||
    s === "look straight"
  ) {
    return { script: `${BRIDGE}/kuku-center`, args: [], label: "Centering servo to 90° (FRONT)" };
  }

  // Servo: Span / Scan
  if (
    s === "span" ||
    s === "scan" ||
    s === "sweep" ||
    s === "pan" ||
    s === "us scan" ||
    s === "sweep servo" ||
    s === "look around"
  ) {
    return { script: `${BRIDGE}/kuku-span`, args: [], label: "Slow front radar sweep (45° - 135°)" };
  }

  // Wi-Fi AP Scan & Switch
  if (s === "wifiscan" || s === "wifi scan" || s === "scan wifi") {
    return { script: `${BRIDGE}/kuku-wifiscan`, args: [], label: "Scanning nearby Wi-Fi APs" };
  }
  if (s === "wifi reset") {
    return { script: `${BRIDGE}/kuku-wifi`, args: ["reset"], label: "Resetting Wi-Fi AP to default" };
  }
  if (s.startsWith("wifi ")) {
    const rawTrimmed = String(text).replace(/@\w+/g, "").trim().replace(/^\//, "").trim();
    const rest = rawTrimmed.slice(4).trim();
    const quoted = rest.match(/^"([^"]{1,32})"(?:\s+"([^"]{0,64})"|\s+(\S{0,64}))?$/);
    const ssid = quoted ? quoted[1] : (rest.split(/\s+/)[0] || "").slice(0, 32);
    const pass = quoted ? (quoted[2] ?? quoted[3] ?? "") : rest.split(/\s+/).slice(1).join(" ").slice(0, 64);
    if (ssid) {
      return { script: `${BRIDGE}/kuku-wifi`, args: pass ? [ssid, pass] : [ssid], label: `Switching Wi-Fi AP to ${ssid}` };
    }
  }

  // Status & Telemetry
  if (
    s === "status" ||
    s === "robot status" ||
    s === "nav" ||
    s === "state" ||
    s === "telemetry" ||
    s === "report" ||
    s === "sensor" ||
    s === "sensors" ||
    s === "info"
  ) {
    return { script: `${BRIDGE}/kuku-robot`, args: ["status"], label: "Querying robot status" };
  }

  // Help & Info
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
    return { help: true, text: HELP_TEXT };
  }

  // If text does not match any robot command, return null so it passes through without blocking
  return null;
}

function runAction(action) {
  return new Promise((resolve) => {
    if (action.help) {
      resolve(action.text);
      return;
    }
    execFile("bash", [action.script, ...action.args], { timeout: 20000 }, (err, stdout, stderr) => {
      if (err) {
        log(`exec error: ${err.message}`);
        resolve(`⚠️ ${action.label} error: ${stderr || err.message}`);
        return;
      }
      const out = String(stdout || "").trim();
      log(`exec success: ${out}`);
      if (!out) {
        resolve(`✅ Robot command executed: ${action.label}`);
        return;
      }
      resolve(`✅ ${out}`);
    });
  });
}

export default {
  id: "kuku-direct-control",
  name: "Kuku Robot Direct Fast-Path Control",
  description: "Direct zero-LLM fast-path for all Kuku robot chassis commands.",
  register(api) {
    log("Plugin registered");
    try {
      api.on(
        "before_dispatch",
        async (event, ctx) => {
          log(`before_dispatch: event=${JSON.stringify(event)} ctx=${JSON.stringify(ctx)}`);
          const body = event?.content ?? event?.body ?? ctx?.bodyForAgent ?? ctx?.body ?? "";
          const action = resolveRobotAction(body);
          if (!action) return;
          const result = await runAction(action);
          return { handled: true, text: result };
        },
        { timeoutMs: 25000 }
      );
    } catch (e) {
      log(`before_dispatch err: ${e.message}`);
    }

    try {
      api.on(
        "before_agent_reply",
        async (event, ctx) => {
          log(`before_agent_reply: event=${JSON.stringify(event)} ctx=${JSON.stringify(ctx)}`);
          const body = event?.cleanedBody ?? event?.body ?? "";
          const action = resolveRobotAction(body);
          if (!action) return;
          const result = await runAction(action);
          return { handled: true, reply: { text: result } };
        },
        { timeoutMs: 25000, eligibleTriggers: ["user"] }
      );
    } catch (e) {
      log(`before_agent_reply err: ${e.message}`);
    }
  }
};
