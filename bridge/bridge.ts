#!/usr/bin/env node
/**
 * bridge.ts  —  Kuku / OpenClaw → MQTT Bridge
 * ─────────────────────────────────────────────
 * Consumes emotion events from OpenClaw (via its event bus, REST hook,
 * or any IPC mechanism you have available) and publishes the matching
 * MQTT JSON command to the Mega's command topic.
 *
 * Run:  npx ts-node bridge.ts
 * Or compile first:  tsc && node dist/bridge.js
 *
 * Dependencies:  npm install mqtt dotenv
 * Dev deps:      npm install -D typescript @types/node ts-node
 *
 * Environment variables (put them in a .env file, never commit it):
 *   MQTT_HOST       MQTT broker hostname or IP
 *   MQTT_PORT       MQTT broker port (default 1883)
 *   MQTT_USER       MQTT username (optional)
 *   MQTT_PASSWORD   MQTT password (optional)
 *   DEVICE_ID       Device ID, must match firmware (default: mega1280-kuku-01)
 */

import mqtt from "mqtt";
import * as dotenv from "dotenv";

dotenv.config();

// ── Configuration ─────────────────────────────────────────────────────
const MQTT_HOST    = process.env.MQTT_HOST     ?? "localhost";
const MQTT_PORT    = parseInt(process.env.MQTT_PORT ?? "1883", 10);
const MQTT_USER    = process.env.MQTT_USER     ?? "";
const MQTT_PASS    = process.env.MQTT_PASSWORD ?? "";
const DEVICE_ID    = process.env.DEVICE_ID     ?? "mega1280-kuku-01";

const TOPIC_CMD    = `kuku/${DEVICE_ID}/command`;
const TOPIC_STATUS = `kuku/${DEVICE_ID}/status`;
const TOPIC_EVENT  = `kuku/${DEVICE_ID}/event`;

const VALID_EMOTIONS = new Set([
    "neutral", "happy", "sad", "angry",
    "surprised", "thinking", "sleeping", "offline"
]);

// ── Types ─────────────────────────────────────────────────────────────
interface KukuCommand {
    v:       number;          // protocol version, always 1
    id:      string;          // unique request ID
    emotion: string;          // one of VALID_EMOTIONS
    ttl?:    number;          // optional TTL in seconds
}

// ── MQTT client ───────────────────────────────────────────────────────
const connectUrl = `mqtt://${MQTT_HOST}:${MQTT_PORT}`;
const clientOpts: mqtt.IClientOptions = {
    clientId:   `kuku-bridge-${Date.now()}`,
    clean:       true,
    username:    MQTT_USER || undefined,
    password:    MQTT_PASS || undefined,
    reconnectPeriod: 3000,
};

const mqttClient = mqtt.connect(connectUrl, clientOpts);

mqttClient.on("connect", () => {
    console.log(`[BRIDGE] Connected to MQTT broker at ${connectUrl}`);
    // Subscribe to device events so we can log acks.
    mqttClient.subscribe(TOPIC_EVENT, (err) => {
        if (!err) console.log(`[BRIDGE] Subscribed to ${TOPIC_EVENT}`);
    });
    mqttClient.subscribe(TOPIC_STATUS, (err) => {
        if (!err) console.log(`[BRIDGE] Subscribed to ${TOPIC_STATUS}`);
    });
});

mqttClient.on("message", (topic, message) => {
    if (topic === TOPIC_EVENT) {
        console.log(`[BRIDGE] Device ack: ${message.toString()}`);
    } else if (topic === TOPIC_STATUS) {
        console.log(`[BRIDGE] Device status: ${message.toString()}`);
    }
});

mqttClient.on("error", (err) => console.error("[BRIDGE] MQTT error:", err.message));
mqttClient.on("offline", ()  => console.warn("[BRIDGE] MQTT offline, will retry..."));

// ── Public API: publish an emotion command ────────────────────────────
let requestCounter = 0;

/**
 * Publish an emotion command to the Mega device.
 * @param emotion  One of the 8 valid emotions.
 * @param ttl      Optional TTL in seconds (omit or 0 for no expiry).
 * @returns        The request ID string, or null if validation failed.
 */
export function publishEmotion(emotion: string, ttl?: number): string | null {
    const normalised = emotion.toLowerCase().trim();

    if (!VALID_EMOTIONS.has(normalised)) {
        console.error(`[BRIDGE] Invalid emotion: "${emotion}". Ignored.`);
        return null;
    }

    const id = `req-${Date.now()}-${++requestCounter}`;
    const cmd: KukuCommand = { v: 1, id, emotion: normalised };
    if (ttl && ttl > 0) cmd.ttl = ttl;

    const payload = JSON.stringify(cmd);
    if (payload.length > 160) {
        console.error(`[BRIDGE] Payload too large (${payload.length} bytes). Ignored.`);
        return null;
    }

    mqttClient.publish(TOPIC_CMD, payload, { retain: false, qos: 0 }, (err) => {
        if (err) {
            console.error(`[BRIDGE] Publish error: ${err.message}`);
        } else {
            console.log(`[BRIDGE] Published → ${TOPIC_CMD}: ${payload}`);
        }
    });

    return id;
}

// ── OpenClaw integration shim ─────────────────────────────────────────
/**
 * Call this function from your OpenClaw emotion event handler.
 *
 * Example OpenClaw pseudo-integration:
 *   openclaw.on("emotion", (event) => {
 *       handleKukuEmotion(event.emotion, event.ttl);
 *   });
 *
 * @param rawEmotion  The emotion string from OpenClaw.
 * @param ttlSeconds  Optional TTL.
 */
export function handleKukuEmotion(rawEmotion: string, ttlSeconds?: number): void {
    // Normalise OpenClaw-specific names to the firmware's vocabulary.
    const mapping: Record<string, string> = {
        // Add any OpenClaw-specific aliases here:
        "joy":       "happy",
        "anger":     "angry",
        "surprise":  "surprised",
        "sleep":     "sleeping",
        "idle":      "neutral",
        "wonder":    "thinking",
        "error":     "offline",
    };
    const mapped = mapping[rawEmotion.toLowerCase()] ?? rawEmotion;
    publishEmotion(mapped, ttlSeconds);
}

// ── Standalone demo / test harness ────────────────────────────────────
// Remove or guard this block when importing bridge as a module.
if (require.main === module) {
    console.log("[BRIDGE] Running in standalone demo mode.");
    console.log(`[BRIDGE] Device ID: ${DEVICE_ID}`);
    console.log(`[BRIDGE] Command topic: ${TOPIC_CMD}`);

    // Cycle through emotions every 5 seconds for testing.
    const demoEmotions = ["happy", "sad", "angry", "surprised", "thinking", "sleeping", "neutral"];
    let demoIndex = 0;

    const demoInterval = setInterval(() => {
        const emotion = demoEmotions[demoIndex % demoEmotions.length];
        publishEmotion(emotion);
        demoIndex++;
        if (demoIndex >= demoEmotions.length) {
            clearInterval(demoInterval);
            console.log("[BRIDGE] Demo complete. Staying connected for ack messages.");
            // Keep process alive for 5 more seconds to receive acks.
            setTimeout(() => process.exit(0), 5000);
        }
    }, 5000);
}
