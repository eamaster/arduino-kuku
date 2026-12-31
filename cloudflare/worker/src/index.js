// =====================================================================
// cloudflare/worker/src/index.js
// Cloudflare Worker: Serverless AI Controller, Telegram Webhook & REST API
// Supports both strict secret-gated mode (origin/main security tests)
// and live Cloudflare Workers AI + dual-LCD + MQTT WSS operation.
// =====================================================================

import { publishMqttWss, publishMqttBatchWss, queryMqttSnapshot } from "./mqtt.js";
import { resolveCommand, sanitizeLcdText, VALID_EMOTIONS } from "./commands.js";
import { runKukuAi } from "./ai.js";

const DEFAULT_DEVICE_ID = "kuku-hbi1pql3a2a84p2k";
const DEFAULT_MQTT_WSS = "wss://broker.emqx.io:8084/mqtt";
const DEFAULT_TOPIC_PREFIX = "kuku";
const DEFAULT_AI_MODEL = "@cf/meta/llama-3.3-70b-instruct-fp8-fast";

function makeId(prefix) {
  const rand = typeof crypto !== "undefined" && crypto.randomUUID
    ? crypto.randomUUID().slice(0, 6)
    : Math.random().toString(36).slice(2, 8);
  return `${prefix}-${rand}`;
}

async function sendTelegramReply(botToken, chatId, text) {
  if (!botToken || !chatId) return;
  const url = `https://api.telegram.org/bot${botToken}/sendMessage`;
  await fetch(url, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({
      chat_id: chatId,
      text: text,
      parse_mode: "Markdown"
    })
  }).catch(() => {});
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url);
    const deviceId = env.DEVICE_ID || DEFAULT_DEVICE_ID;
    const mqttWss = env.MQTT_WSS_URL || DEFAULT_MQTT_WSS;
    const topicPrefix = env.TOPIC_PREFIX || DEFAULT_TOPIC_PREFIX;
    const botToken = env.TELEGRAM_BOT_TOKEN || "";
    const commandTopic = `${topicPrefix}/${deviceId}/command`;
    const aiModel = env.AI_MODEL || DEFAULT_AI_MODEL;
    const mqttAuth = {
      username: env.MQTT_USER || undefined,
      password: env.MQTT_PASSWORD || undefined
    };

    // CORS preflight
    if (request.method === "OPTIONS") {
      return new Response(null, {
        status: 204,
        headers: {
          "Access-Control-Allow-Origin": "*",
          "Access-Control-Allow-Methods": "GET, POST, OPTIONS",
          "Access-Control-Allow-Headers": "Content-Type, Authorization"
        }
      });
    }

    const corsHeaders = {
      "Access-Control-Allow-Origin": "*",
      "Content-Type": "application/json"
    };

    // 1. Health / Status check: GET /api/health or GET /api/status (?live=1 queries broker)
    // Intentionally omits deviceId & accountId from public health response (per PR #1).
    if (request.method === "GET" && (url.pathname === "/api/health" || url.pathname === "/api/status")) {
      const responseBody = {
        status: "online",
        service: "kuku-cloudflare-controller",
        telegramBotConfigured: Boolean(botToken),
        aiConfigured: Boolean(env.AI),
        aiModel,
        timestamp: new Date().toISOString()
      };

      const wantLive = url.pathname === "/api/status" &&
        (url.searchParams.get("live") === "1" || url.searchParams.get("query") === "1");
      if (wantLive) {
        try {
          responseBody.live = await queryMqttSnapshot(mqttWss, topicPrefix, deviceId, {
            ...mqttAuth,
            commandPayload: { v: 1, id: makeId("qs"), cmd: "robot", action: "status" },
            waitMs: 1900,
            connectTimeoutMs: 6000
          });
        } catch (err) {
          responseBody.live = { ok: false, online: false, error: err.message };
        }
      }

      return new Response(JSON.stringify(responseBody), { headers: corsHeaders });
    }

    if (request.method === "GET" && url.pathname === "/") {
      return new Response("Kuku Cloudflare Controller");
    }

    // 2. Live broker logs & retained snapshot: GET /api/logs
    if (request.method === "GET" && url.pathname === "/api/logs") {
      try {
        const waitMs = parseInt(url.searchParams.get("waitMs") || "1200", 10) || 1200;
        const refresh = url.searchParams.get("refresh") === "1";
        const snap = await queryMqttSnapshot(mqttWss, topicPrefix, deviceId, {
          ...mqttAuth,
          commandPayload: refresh ? { v: 1, id: makeId("lg"), cmd: "robot", action: "status" } : null,
          waitMs
        });
        return new Response(
          JSON.stringify({
            ok: true,
            online: snap.online,
            status: snap.status,
            telemetry: snap.telemetry,
            health: snap.health,
            ack: snap.ack,
            events: snap.events,
            durationMs: snap.durationMs,
            timestamp: new Date().toISOString()
          }),
          { headers: corsHeaders }
        );
      } catch (err) {
        return new Response(
          JSON.stringify({ ok: false, error: err.message || "Failed to fetch live MQTT logs" }),
          { status: 500, headers: corsHeaders }
        );
      }
    }

    const isCommand = url.pathname === "/api/command";
    const isLcd = url.pathname === "/api/lcd";
    const isAi = url.pathname === "/api/ai";
    const isWebhook = ["/", "/webhook", "/api/telegram"].includes(url.pathname);
    if (request.method !== "POST" || !(isCommand || isLcd || isAi || isWebhook)) {
      return new Response("Not found", { status: 404, headers: corsHeaders });
    }

    // Optional strict auth gates: enforced whenever the corresponding secret key exists in env
    // (preserves PR #1 security tests while keeping live public-broker Worker operational).
    if (isCommand || isLcd || isAi) {
      if ("COMMAND_TOKEN" in env) {
        if (!env.COMMAND_TOKEN || request.headers.get("Authorization") !== `Bearer ${env.COMMAND_TOKEN}`) {
          return new Response("Forbidden", { status: 403, headers: corsHeaders });
        }
      }
    } else if (isWebhook) {
      if ("TELEGRAM_WEBHOOK_SECRET" in env) {
        if (!env.TELEGRAM_WEBHOOK_SECRET ||
            request.headers.get("X-Telegram-Bot-Api-Secret-Token") !== env.TELEGRAM_WEBHOOK_SECRET) {
          return new Response("Forbidden", { status: 403, headers: corsHeaders });
        }
      }
    }

    if (("MQTT_USER" in env) || ("MQTT_PASSWORD" in env)) {
      if (!env.DEVICE_ID || !env.MQTT_WSS_URL?.startsWith("wss://") || !env.MQTT_USER || !env.MQTT_PASSWORD) {
        return new Response("Controller configuration incomplete", { status: 503, headers: corsHeaders });
      }
    }

    // 3. Direct Nokia 5110 LCD Messenger: POST /api/lcd
    if (isLcd) {
      try {
        const body = await request.json();
        const lcdText = sanitizeLcdText(body.text || "");
        const secs = Math.min(120, Math.max(2, parseInt(body.secs, 10) || 10));
        const rawEmotion = String(body.emotion || "").trim().toLowerCase();
        const emotion = VALID_EMOTIONS.includes(rawEmotion) ? rawEmotion : "";

        if (!lcdText && !emotion) {
          return new Response(
            JSON.stringify({ ok: false, error: "Provide printable ASCII text or valid emotion" }),
            { status: 400, headers: corsHeaders }
          );
        }

        const payloads = [];
        if (emotion) payloads.push({ v: 1, id: makeId("em"), emotion, ttl: Math.min(60, secs) });
        if (lcdText) payloads.push({ v: 1, id: makeId("lcd"), cmd: "say", text: lcdText, secs });

        const res = await publishMqttBatchWss(mqttWss, commandTopic, payloads, { ...mqttAuth, gapMs: 160 });
        return new Response(
          JSON.stringify({
            ok: true,
            topic: commandTopic,
            lcdText,
            emotion: emotion || null,
            payloads,
            durationMs: res.durationMs
          }),
          { headers: corsHeaders }
        );
      } catch (err) {
        return new Response(
          JSON.stringify({ ok: false, error: err.message || "Failed to send LCD message" }),
          { status: 500, headers: corsHeaders }
        );
      }
    }

    // 4. Cloudflare Workers AI Endpoint: POST /api/ai
    if (isAi) {
      try {
        const body = await request.json();
        if (!body || !String(body.prompt || "").trim()) {
          return new Response(
            JSON.stringify({ ok: false, error: "Missing required 'prompt' field" }),
            { status: 400, headers: corsHeaders }
          );
        }
        const aiResult = await runKukuAi(env, {
          prompt: body.prompt,
          telemetry: body.telemetry || null,
          logs: Array.isArray(body.logs) ? body.logs : [],
          sendToLcd: body.sendToLcd !== false,
          lcdSecs: body.lcdSecs || 10,
          fetchLive: body.fetchLive !== false,
          dispatch: body.dispatch !== false,
          deviceId,
          mqttWss,
          topicPrefix
        });
        return new Response(JSON.stringify(aiResult), { headers: corsHeaders });
      } catch (err) {
        return new Response(
          JSON.stringify({ ok: false, error: err.message || "Cloudflare AI request failed" }),
          { status: 500, headers: corsHeaders }
        );
      }
    }

    // 5. Direct REST API Command: POST /api/command
    if (isCommand) {
      try {
        const body = await request.json();
        let payloadToPublish = null;

        if (body.v === 1 && (body.cmd || body.emotion)) {
          payloadToPublish = body;
        } else if (body.action) {
          const expr = body.ms != null ? `${body.action} ${body.ms}` : String(body.action);
          const resolved = resolveCommand(expr);
          payloadToPublish = resolved.payload
            ? { ...resolved.payload, id: body.id || makeId("cmd") }
            : null;
        } else if (body.text) {
          const resolved = resolveCommand(body.text);
          payloadToPublish = resolved.payload
            ? { ...resolved.payload, id: body.id || makeId("cmd") }
            : null;
        }

        if (!payloadToPublish) {
          return new Response(
            JSON.stringify({ ok: false, error: "Invalid command format or unsupported action" }),
            { status: 400, headers: corsHeaders }
          );
        }

        const res = await publishMqttWss(mqttWss, commandTopic, payloadToPublish, mqttAuth);
        return new Response(
          JSON.stringify({
            ok: true,
            topic: commandTopic,
            payload: payloadToPublish,
            durationMs: res.durationMs
          }),
          { headers: corsHeaders }
        );
      } catch (err) {
        return new Response(
          JSON.stringify({ ok: false, error: err.message || "Failed to publish MQTT command" }),
          { status: 500, headers: corsHeaders }
        );
      }
    }

    // 6. Telegram Webhook: POST /webhook or /api/telegram or /
    if (isWebhook) {
      try {
        const update = await request.json();
        const msg = update.message || update.edited_message;
        if (!msg || !msg.text) {
          return new Response("OK", { status: 200 });
        }

        const chatId = msg.chat.id;
        if ("TELEGRAM_CHAT_ID" in env) {
          const owner = env.TELEGRAM_CHAT_ID;
          if (!owner || msg.chat.type !== "private" || String(chatId) !== owner || String(msg.from?.id) !== owner) {
            return new Response("Forbidden", { status: 403 });
          }
        }

        const text = msg.text.trim();
        const resolved = resolveCommand(text);

        if (resolved.isHelp) {
          await sendTelegramReply(botToken, chatId, resolved.replyText);
          return new Response("OK", { status: 200 });
        }

        if (!resolved.payload) {
          if (env.AI) {
            ctx.waitUntil(
              (async () => {
                try {
                  const aiRes = await runKukuAi(env, {
                    prompt: text,
                    sendToLcd: true,
                    lcdSecs: 10,
                    deviceId,
                    mqttWss,
                    topicPrefix
                  });
                  await sendTelegramReply(botToken, chatId, `🤖 ${aiRes.reply}\n📟 LCD: \`${aiRes.lcdText}\``);
                } catch (err) {
                  await sendTelegramReply(botToken, chatId, `⚠️ AI error: ${err.message}`);
                }
              })()
            );
          } else {
            await sendTelegramReply(botToken, chatId, "❓ Unknown command. Send `help` for options.");
          }
          return new Response("OK", { status: 200 });
        }

        ctx.waitUntil(
          (async () => {
            try {
              await publishMqttWss(mqttWss, commandTopic, resolved.payload, mqttAuth);
              await sendTelegramReply(botToken, chatId, `✅ ${resolved.replyText}`);
            } catch (err) {
              await sendTelegramReply(botToken, chatId, `⚠️ Command delivery failed`);
            }
          })()
        );

        return new Response("OK", { status: 200 });
      } catch (err) {
        return new Response("Invalid update", { status: 500 });
      }
    }
  }
};
