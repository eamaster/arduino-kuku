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
  "• `manual` or `/manual` — Switch to Manual Steering mode\n\n" +
  "🔹 *Manual Driving:*\n" +
  "• `fwd` or `/fwd` — Drive forward\n" +
  "• `back` or `/back` — Reverse backward\n" +
  "• `left` or `/left` — Pivot left\n" +
  "• `right` or `/right` — Pivot right\n" +
  "• `stop` or `/stop` — Stop motors immediately\n\n" +
  "🔹 *Ultrasonic Servo:*\n" +
  "• `center` or `/center` — Lock US servo forward (90°)\n" +
  "• `span` or `/span` — Sweep US servo (safe bounds 30°–150°)\n\n" +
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
  if (
    s === "fwd" ||
    s === "forward" ||
    s === "forwards" ||
    s === "go" ||
    s === "drive forward" ||
    s === "go forward" ||
    s === "move forward" ||
    s === "ahead" ||
    s === "straight"
  ) {
    return { script: `${BRIDGE}/kuku-fwd`, args: [], label: "Moving FORWARD" };
  }

  // Motion: Backward
  if (
    s === "back" ||
    s === "backward" ||
    s === "backwards" ||
    s === "reverse" ||
    s === "go back" ||
    s === "move back" ||
    s === "drive back"
  ) {
    return { script: `${BRIDGE}/kuku-back`, args: [], label: "Reversing BACKWARD" };
  }

  // Motion: Left
  if (
    s === "left" ||
    s === "turn left" ||
    s === "go left" ||
    s === "pivot left" ||
    s === "spin left"
  ) {
    return { script: `${BRIDGE}/kuku-left`, args: [], label: "Turning LEFT" };
  }

  // Motion: Right
  if (
    s === "right" ||
    s === "turn right" ||
    s === "go right" ||
    s === "pivot right" ||
    s === "spin right"
  ) {
    return { script: `${BRIDGE}/kuku-right`, args: [], label: "Turning RIGHT" };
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
    return { script: `${BRIDGE}/kuku-span`, args: [], label: "Sweeping US servo (30° - 150°)" };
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

  // If text doesn't match a specific command, provide help & telemetry rather than crashing to 429 LLM
  return {
    help: true,
    text: `🤖 Unrecognized command: "${text}"\n\n${HELP_TEXT}`
  };
}

function runAction(action) {
  return new Promise((resolve) => {
    if (action.help) {
      resolve(action.text);
      return;
    }
    execFile("bash", [action.script, ...action.args], { timeout: 8000 }, (err, stdout, stderr) => {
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
        { timeoutMs: 12000 }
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
        { timeoutMs: 12000, eligibleTriggers: ["user"] }
      );
    } catch (e) {
      log(`before_agent_reply err: ${e.message}`);
    }
  }
};
