#!/usr/bin/env node
/**
 * bridge.ts  --  Kuku / OpenClaw -> MQTT Bridge
 * ---------------------------------------------
 * Consumes events from OpenClaw (or host automation) and publishes bounded
 * <=160-byte MQTT JSON commands to `kuku/<DEVICE_ID>/command`, while observing
 * `/status`, `/event`, `/telemetry`, and `/health`.
 *
 * Run demo:   npm run demo
 * Type-check: npm run typecheck
 */

import mqtt from "mqtt";
import {
  MQTT_URL,
  MQTT_USER,
  MQTT_PASSWORD,
  DEVICE_ID,
  CMD_VERSION,
  CMD_MAX_BYTES,
  VALID_EMOTIONS,
  EMOTION_ALIASES,
  ROBOT_ACTIONS,
  topics,
  makeClientId,
} from "./config";

const T = topics(DEVICE_ID);
const EMOTION_SET = new Set<string>(VALID_EMOTIONS);
const ROBOT_ACTION_SET = new Set<string>(ROBOT_ACTIONS);

// -- Protocol Payload Types ------------------------------------------------
export type RobotMode = "off" | "auto" | "manual";
export type RobotAction = "fwd" | "back" | "left" | "right" | "stop" | "scan" | "span";

export interface KukuCommandPayload {
  v: number;
  id: string;
  emotion?: string;
  ttl?: number;
  cmd?:
    | "robot"
    | "say"
    | "temp"
    | "light"
    | "buzz"
    | "alert"
    | "autosleep"
    | "ir"
    | "health"
    | "wifiscan"
    | "scan"
    | "scanreport";
  [key: string]: unknown;
}

// -- MQTT Client -----------------------------------------------------------
const clientOpts: mqtt.IClientOptions = {
  clientId: makeClientId("bridge"),
  clean: true,
  username: MQTT_USER,
  password: MQTT_PASSWORD,
  reconnectPeriod: 3000,
};

export const mqttClient = mqtt.connect(MQTT_URL, clientOpts);

mqttClient.on("connect", () => {
  console.log(`[BRIDGE] Connected to ${new URL(MQTT_URL).host}`);
  mqttClient.subscribe([T.event, T.status, T.health], (err) => {
    if (!err) {
      console.log(`[BRIDGE] Subscribed to ${T.event}, ${T.status}, ${T.health}`);
    }
  });
});

mqttClient.on("message", (topic, message) => {
  const body = message.toString();
  if (topic === T.event) {
    console.log(`[BRIDGE] Event: ${body}`);
  } else if (topic === T.status) {
    console.log(`[BRIDGE] Status: ${body}`);
  } else if (topic === T.health) {
    console.log(`[BRIDGE] Health: ${body}`);
  }
});

mqttClient.on("error", (err) => console.error("[BRIDGE] MQTT error:", err.message));
mqttClient.on("offline", () => console.warn("[BRIDGE] MQTT offline, will retry..."));

// -- Command Publishers ----------------------------------------------------
let requestCounter = 0;

function nextId(): string {
  return `req-${Date.now().toString(36)}-${++requestCounter}`;
}

export function publishCommand(cmd: KukuCommandPayload): string | null {
  const payload = JSON.stringify(cmd);
  if (Buffer.byteLength(payload, "utf8") > CMD_MAX_BYTES) {
    console.error(`[BRIDGE] Payload too large (${payload.length} > ${CMD_MAX_BYTES} bytes). Ignored.`);
    return null;
  }

  mqttClient.publish(T.command, payload, { retain: false, qos: 0 }, (err) => {
    if (err) {
      console.error(`[BRIDGE] Publish error: ${err.message}`);
    } else {
      console.log(`[BRIDGE] Published -> ${T.command}: ${payload}`);
    }
  });

  return cmd.id;
}

export function publishEmotion(emotion: string, ttl?: number): string | null {
  const normalised = emotion.toLowerCase().trim();
  if (!EMOTION_SET.has(normalised)) {
    console.error(`[BRIDGE] Invalid emotion: "${emotion}". Ignored.`);
    return null;
  }
  const cmd: KukuCommandPayload = { v: CMD_VERSION, id: nextId(), emotion: normalised };
  if (ttl && ttl > 0) cmd.ttl = ttl;
  return publishCommand(cmd);
}

export function publishSay(text: string, secs = 10): string | null {
  const trimmed = text.trim().slice(0, 48);
  if (!trimmed) return null;
  return publishCommand({
    v: CMD_VERSION,
    id: nextId(),
    cmd: "say",
    text: trimmed,
    secs: Math.max(2, Math.min(120, Math.trunc(secs))),
  });
}

export function publishRobot(opts: {
  on?: boolean;
  mode?: RobotMode;
  action?: RobotAction;
  speed?: number;
  ms?: number;
}): string | null {
  const cmd: KukuCommandPayload = { v: CMD_VERSION, id: nextId(), cmd: "robot" };
  if (opts.on !== undefined) cmd.on = opts.on;
  if (opts.mode) cmd.mode = opts.mode;
  if (opts.action) {
    if (!ROBOT_ACTION_SET.has(opts.action)) {
      console.error(`[BRIDGE] Invalid robot action: "${opts.action}".`);
      return null;
    }
    cmd.action = opts.action;
    if (!cmd.mode) cmd.mode = "manual";
  }
  if (opts.speed !== undefined) cmd.speed = Math.max(0, Math.min(255, Math.trunc(opts.speed)));
  if (opts.ms !== undefined) cmd.ms = Math.max(0, Math.min(60000, Math.trunc(opts.ms)));
  return publishCommand(cmd);
}

export function handleKukuEmotion(rawEmotion: string, ttlSeconds?: number): void {
  const key = rawEmotion.toLowerCase().trim();
  const mapped = EMOTION_ALIASES[key] ?? key;
  publishEmotion(mapped, ttlSeconds);
}

// -- Standalone Demo -------------------------------------------------------
if (require.main === module) {
  console.log("[BRIDGE] Running standalone emotion cycle demo.");
  console.log(`[BRIDGE] Device ID: ${DEVICE_ID} | Topic: ${T.command}`);

  const demoEmotions = ["happy", "sad", "angry", "surprised", "thinking", "sleeping", "neutral"];
  let demoIndex = 0;

  const demoInterval = setInterval(() => {
    publishEmotion(demoEmotions[demoIndex % demoEmotions.length]);
    demoIndex++;
    if (demoIndex >= demoEmotions.length) {
      clearInterval(demoInterval);
      console.log("[BRIDGE] Demo complete. Waiting 5s for final ACKs...");
      setTimeout(() => {
        mqttClient.end();
        process.exit(0);
      }, 5000);
    }
  }, 5000);
}
