// =====================================================================
// cloudflare/worker/src/ai.js
// Cloudflare Workers AI (env.AI) controller for Kuku Robot:
//   - Natural-language commands validated via commands.js resolveCommand()
//   - Live telemetry & event log Q&A / summarization
//   - Synchronized Nokia 5110 physical LCD & Dashboard LCD messaging
// =====================================================================

import { resolveCommand, sanitizeLcdText, VALID_EMOTIONS, LCD_MAX_CHARS } from "./commands.js";
import { publishMqttBatchWss, queryMqttSnapshot } from "./mqtt.js";

const DEFAULT_PRIMARY_MODEL = "@cf/meta/llama-3.3-70b-instruct-fp8-fast";
const DEFAULT_FALLBACK_MODEL = "@cf/meta/llama-3.1-8b-instruct-fp8";

const SYSTEM_PROMPT = `You are Kuku AI, the edge assistant for the Kuku Arduino Mega 1280 robot.
Reply ONLY with a single valid JSON object (no markdown fences, no extra prose) matching:
{
  "reply": "Concise answer or action confirmation (1-3 sentences, plain text).",
  "command": "Optional Kuku command string (fwd 1000, back 1000, left 600, right 600, stop, scan, center, auto, manual, off, speed 220, status, temp, caltemp 24.0, temp offset -4.5, temp reset, wifiscan) or empty string.",
  "emotion": "Optional face emotion (happy, sad, thinking, angry, surprised, sleeping, neutral) or empty string.",
  "lcdText": "Short printable ASCII message <=48 chars for Nokia 5110 3x14 LCD using | for line breaks."
}
Rules:
- Use only the telemetry, health, and logs provided in the user message. Never invent sensor values.
- If the robot appears offline, report it honestly in reply and lcdText.
- Keep lcdText crisp, uppercase or clean ASCII, separated by | into at most 3 short lines (each ~14 chars).
- Never output raw emojis or non-ASCII inside lcdText.`;

function makeReqId(prefix = "cf") {
  const rand = typeof crypto !== "undefined" && crypto.randomUUID
    ? crypto.randomUUID().slice(0, 6)
    : Math.random().toString(36).slice(2, 8);
  return `${prefix}-${rand}`;
}

function needsLiveSnapshot(prompt, telemetry) {
  if (!telemetry) return true;
  const s = String(prompt || "").toLowerCase();
  return /\b(status|telemetry|sensor|temp|temperature|light|cliff|hole|distance|obstacle|rssi|wifi|log|logs|health|online|offline|report|summary|summarize|check|battery|mode)\b/.test(s);
}

function userAskedForLcd(prompt) {
  const s = String(prompt || "").toLowerCase();
  return /\b(lcd|display|screen|say|show|message|msg|print|write)\b/.test(s);
}

function formatCompactTelemetry(snap, fallbackTel) {
  const t = snap?.telemetry || fallbackTel || null;
  const h = snap?.health || null;
  const a = snap?.ack || null;
  const parts = [];
  if (snap) parts.push(`online=${snap.online}`);
  if (t) parts.push(`telemetry=${JSON.stringify(t)}`);
  if (a) parts.push(`ack=${JSON.stringify(a)}`);
  if (h) parts.push(`health=${JSON.stringify(h)}`);
  return parts.length ? parts.join("\n") : "No telemetry available yet.";
}

function formatCompactLogs(logs) {
  if (!Array.isArray(logs) || logs.length === 0) return "No recent logs provided.";
  return logs
    .slice(-25)
    .map((entry) => {
      if (typeof entry === "string") return entry.slice(0, 180);
      const ts = entry.ts || "";
      const dir = entry.dir || entry.topic || "LOG";
      const text = entry.summary || entry.text || JSON.stringify(entry.data || entry);
      return `[${ts} ${dir}] ${String(text).slice(0, 160)}`;
    })
    .join("\n");
}

function extractAiJson(rawOutput) {
  let text = "";
  if (typeof rawOutput === "string") {
    text = rawOutput;
  } else if (rawOutput && typeof rawOutput.response === "string") {
    text = rawOutput.response;
  } else if (rawOutput && typeof rawOutput.response === "object" && rawOutput.response !== null) {
    return rawOutput.response;
  } else if (rawOutput?.choices?.[0]?.message?.content) {
    text = String(rawOutput.choices[0].message.content);
  } else {
    text = JSON.stringify(rawOutput || {});
  }

  const trimmed = text.trim()
    .replace(/^```(?:json)?\s*/i, "")
    .replace(/\s*```$/i, "")
    .trim();

  try {
    return JSON.parse(trimmed);
  } catch {
    const start = trimmed.indexOf("{");
    const end = trimmed.lastIndexOf("}");
    if (start >= 0 && end > start) {
      try {
        return JSON.parse(trimmed.slice(start, end + 1));
      } catch {}
    }
    return { reply: trimmed.slice(0, 420), command: "", emotion: "", lcdText: "" };
  }
}

function buildDeterministicFallback(prompt, snap, fallbackTel, logs) {
  const direct = resolveCommand(prompt);
  const t = snap?.telemetry || fallbackTel || null;
  if (direct.payload && direct.payload.cmd === "say") {
    return {
      reply: `Sent LCD message: "${direct.payload.text}"`,
      command: "",
      emotion: "happy",
      lcdText: direct.payload.text
    };
  }
  if (direct.payload) {
    return {
      reply: direct.replyText.replace(/[*_`]/g, ""),
      command: prompt,
      emotion: direct.payload.emotion || "",
      lcdText: sanitizeLcdText(direct.payload.action ? `CMD: ${direct.payload.action.toUpperCase()}|KUKU AI` : "KUKU AI|CMD SENT")
    };
  }
  const bits = [];
  if (t?.mode) bits.push(`MODE ${String(t.mode).toUpperCase()}`);
  if (t?.cm != null) bits.push(`${t.cm}CM`);
  if (t?.tempC != null) bits.push(`${Number(t.tempC).toFixed(1)}C`);
  if (t?.lightPct != null) bits.push(`L${t.lightPct}%`);
  const summary = bits.length ? bits.join(" | ") : (snap?.online ? "ONLINE" : "OFFLINE");
  return {
    reply: bits.length
      ? `Live snapshot: ${bits.join(", ")}. Recent logs: ${Array.isArray(logs) ? logs.length : 0}.`
      : `Kuku is ${snap?.online ? "online" : "offline or awaiting telemetry"}. Recent logs: ${Array.isArray(logs) ? logs.length : 0}.`,
    command: "",
    emotion: "thinking",
    lcdText: sanitizeLcdText(summary)
  };
}

/**
 * Executes a Cloudflare Workers AI request for Kuku, optionally queries live
 * MQTT telemetry/health, validates any command via resolveCommand(), and
 * dispatches command + emotion + Nokia 5110 LCD speech bubble in one batch.
 */
export async function runKukuAi(env, params = {}) {
  const prompt = String(params.prompt || "").trim().slice(0, 800);
  if (!prompt) {
    throw new Error("Missing prompt");
  }

  const deviceId = params.deviceId || env.DEVICE_ID;
  const mqttWss = params.mqttWss || env.MQTT_WSS_URL;
  const topicPrefix = params.topicPrefix || env.TOPIC_PREFIX || "kuku";
  const commandTopic = `${topicPrefix}/${deviceId}/command`;
  const lcdSecs = Math.min(120, Math.max(3, parseInt(params.lcdSecs, 10) || 10));
  const shouldSyncLcd = params.sendToLcd !== false || userAskedForLcd(prompt);
  const fetchLive = params.fetchLive !== false;

  const mqttAuth = { username: env.MQTT_USER || undefined, password: env.MQTT_PASSWORD || undefined };

  // 1. Optional live MQTT snapshot (telemetry + status + health + ack)
  let snapshot = null;
  if (fetchLive && needsLiveSnapshot(prompt, params.telemetry) && mqttWss && deviceId) {
    try {
      snapshot = await queryMqttSnapshot(mqttWss, topicPrefix, deviceId, {
        ...mqttAuth,
        commandPayload: { v: 1, id: makeReqId("qs"), cmd: "robot", action: "status" },
        waitMs: 1700,
        connectTimeoutMs: 5000
      });
    } catch {
      snapshot = null;
    }
  }

  const telSummary = formatCompactTelemetry(snapshot, params.telemetry);
  const logsSummary = formatCompactLogs(params.logs);
  const userMessage = [
    `User request: ${prompt}`,
    "",
    "Live robot telemetry/health:",
    telSummary,
    "",
    "Recent event/command logs:",
    logsSummary
  ].join("\n");

  // 2. Call Cloudflare Workers AI (primary -> fallback -> deterministic)
  const primaryModel = env.AI_MODEL || DEFAULT_PRIMARY_MODEL;
  const fallbackModel = env.AI_FALLBACK_MODEL || DEFAULT_FALLBACK_MODEL;
  let parsed = null;
  let modelUsed = "deterministic-fallback";

  if (env.AI && typeof env.AI.run === "function") {
    const models = primaryModel === fallbackModel ? [primaryModel] : [primaryModel, fallbackModel];
    for (const model of models) {
      try {
        const out = await env.AI.run(model, {
          messages: [
            { role: "system", content: SYSTEM_PROMPT },
            { role: "user", content: userMessage }
          ],
          max_tokens: 360,
          temperature: 0.2
        });
        parsed = extractAiJson(out);
        modelUsed = model;
        break;
      } catch (err) {
        console.warn(`[AI] Model ${model} failed:`, err?.message || err);
      }
    }
  }

  if (!parsed || typeof parsed !== "object") {
    parsed = buildDeterministicFallback(prompt, snapshot, params.telemetry, params.logs);
  }

  // 3. Validate command strictly through shared resolveCommand()
  const reply = String(parsed.reply || "").trim() || "Processed your request.";
  const aiCmdStr = String(parsed.command || "").trim();
  let robotPayload = null;
  let aiSayText = "";

  if (aiCmdStr) {
    const resolvedAi = resolveCommand(aiCmdStr);
    if (resolvedAi.payload) {
      if (resolvedAi.payload.cmd === "say") {
        aiSayText = resolvedAi.payload.text;
      } else if (resolvedAi.payload.emotion && !parsed.emotion) {
        parsed.emotion = resolvedAi.payload.emotion;
      } else if (!(resolvedAi.payload.cmd === "robot" && resolvedAi.payload.action === "status" && snapshot?.ack)) {
        // Use "cfc-" prefix (never "ai-", which KukuMega reserves for advisor.js cron packets)
        robotPayload = { ...resolvedAi.payload, id: makeReqId("cfc") };
      }
    }
  } else {
    // Safety net: if user gave an explicit robot command and LLM left command blank
    const direct = resolveCommand(prompt);
    if (direct.payload) {
      if (direct.payload.cmd === "say") {
        aiSayText = direct.payload.text;
      } else if (direct.payload.emotion && !parsed.emotion) {
        parsed.emotion = direct.payload.emotion;
      } else if (!(direct.payload.cmd === "robot" && direct.payload.action === "status" && snapshot?.ack)) {
        robotPayload = { ...direct.payload, id: makeReqId("cfc") };
      }
    }
  }

  const rawEmotion = String(parsed.emotion || "").trim().toLowerCase();
  const emotion = VALID_EMOTIONS.includes(rawEmotion) ? rawEmotion : "";
  const lcdText = sanitizeLcdText(parsed.lcdText || aiSayText || reply, LCD_MAX_CHARS);

  // 4. Build single ordered MQTT batch (command -> emotion -> say)
  const executedPayloads = [];
  if (robotPayload) {
    executedPayloads.push(robotPayload);
  }
  if (emotion) {
    executedPayloads.push({ v: 1, id: makeReqId("cfe"), emotion, ttl: Math.min(60, Math.max(5, lcdSecs)) });
  }
  if ((shouldSyncLcd || aiSayText) && lcdText) {
    executedPayloads.push({ v: 1, id: makeReqId("cfl"), cmd: "say", text: lcdText, secs: lcdSecs });
  }

  let dispatchError = null;
  if (executedPayloads.length > 0 && params.dispatch !== false && mqttWss && deviceId) {
    try {
      await publishMqttBatchWss(mqttWss, commandTopic, executedPayloads, { ...mqttAuth, gapMs: 160, timeoutMs: 9000 });
    } catch (err) {
      dispatchError = err?.message || "Failed to publish AI command batch";
    }
  }

  return {
    ok: !dispatchError,
    modelUsed,
    reply,
    lcdText,
    emotion: emotion || null,
    executedPayloads,
    dispatchError,
    snapshot
  };
}
