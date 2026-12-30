// =====================================================================
// cloudflare/worker/src/index.js
// Cloudflare Worker: Serverless AI Controller, Telegram Webhook & REST API
// =====================================================================

import { publishMqttWss, publishMqttBatchWss, queryMqttSnapshot } from "./mqtt.js";
import { resolveCommand, sanitizeLcdText, VALID_EMOTIONS } from "./commands.js";
import { runKukuAi } from "./ai.js";

// Safe fallbacks if environment variables are not bound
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

    // 1. Health / Status check: GET /api/health or GET /api/status (?live=1 triggers live MQTT query)
    if (url.pathname === "/api/health" || url.pathname === "/api/status") {
      const responseBody = {
        status: "online",
        service: "kuku-cloudflare-controller",
        accountId: env.CLOUDFLARE_ACCOUNT_ID || "767ce92674d0bd477eef696c995faf16",
        deviceId,
        brokerWss: mqttWss,
        commandTopic,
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

    // 2. Live broker logs & retained snapshot: GET /api/logs
    if (url.pathname === "/api/logs" && request.method === "GET") {
      try {
        const waitMs = parseInt(url.searchParams.get("waitMs") || "1200", 10) || 1200;
        const refresh = url.searchParams.get("refresh") === "1";
        const snap = await queryMqttSnapshot(mqttWss, topicPrefix, deviceId, {
          commandPayload: refresh ? { v: 1, id: makeId("lg"), cmd: "robot", action: "status" } : null,
          waitMs
        });
        return new Response(
          JSON.stringify({
            ok: true,
            deviceId,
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

    // 3. Direct Nokia 5110 LCD Messenger: POST /api/lcd
    if (url.pathname === "/api/lcd" && request.method === "POST") {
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
        if (emotion) {
          payloads.push({ v: 1, id: makeId("em"), emotion, ttl: Math.min(60, secs) });
        }
        if (lcdText) {
          payloads.push({ v: 1, id: makeId("lcd"), cmd: "say", text: lcdText, secs });
        }

        const res = await publishMqttBatchWss(mqttWss, commandTopic, payloads, { gapMs: 160 });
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
    if (url.pathname === "/api/ai" && request.method === "POST") {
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
    if (url.pathname === "/api/command" && request.method === "POST") {
      try {
        const body = await request.json();
        let payloadToPublish = null;

        // If body has direct action (e.g. { action: "fwd", ms: 1000 } or { action: "status" })
        if (body.action) {
          const expr = body.ms != null ? `${body.action} ${body.ms}` : String(body.action);
          const resolved = resolveCommand(expr);
          payloadToPublish = resolved.payload
            ? { ...resolved.payload, id: body.id || makeId("cmd") }
            : {
                v: 1,
                id: body.id || makeId("cmd"),
                cmd: "robot",
                mode: "manual",
                action: body.action,
                ms: body.ms || 1000
              };
        } else if (body.text) {
          const resolved = resolveCommand(body.text);
          payloadToPublish = resolved.payload ? { ...resolved.payload, id: body.id || makeId("cmd") } : null;
        } else if (body.v && (body.cmd || body.emotion)) {
          payloadToPublish = body;
        }

        if (!payloadToPublish) {
          return new Response(
            JSON.stringify({ ok: false, error: "Invalid command format or unsupported action" }),
            { status: 400, headers: corsHeaders }
          );
        }

        const res = await publishMqttWss(mqttWss, commandTopic, payloadToPublish);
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

    // 6. Telegram Webhook: POST /webhook or POST /api/telegram (or POST /)
    if (request.method === "POST") {
      try {
        const update = await request.json();
        const msg = update.message || update.edited_message;

        if (!msg || !msg.text) {
          return new Response("OK", { status: 200 });
        }

        const chatId = msg.chat.id;
        const text = msg.text.trim();
        const resolved = resolveCommand(text);

        if (resolved.isHelp) {
          await sendTelegramReply(botToken, chatId, resolved.replyText);
          return new Response("OK", { status: 200 });
        }

        // Fall back to Cloudflare Workers AI for natural-language Telegram messages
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
              await publishMqttWss(mqttWss, commandTopic, resolved.payload);
              await sendTelegramReply(botToken, chatId, `✅ ${resolved.replyText}`);
            } catch (err) {
              await sendTelegramReply(botToken, chatId, `⚠️ Command error: ${err.message}`);
            }
          })()
        );

        return new Response("OK", { status: 200 });
      } catch (err) {
        return new Response(`Error: ${err.message}`, { status: 500 });
      }
    }

    // Default GET / response
    return new Response(
      `<!DOCTYPE html>
<html>
<head><title>Kuku Cloudflare Controller</title><meta charset="utf-8"></head>
<body style="font-family:sans-serif;max-width:650px;margin:40px auto;line-height:1.6;padding:0 20px;">
  <h2>🤖 Kuku Cloudflare Serverless Controller</h2>
  <p><strong>Status:</strong> Active</p>
  <p><strong>Device ID:</strong> <code>${deviceId}</code></p>
  <p><strong>MQTT Broker:</strong> <code>${mqttWss}</code></p>
  <p><strong>Command Topic:</strong> <code>${commandTopic}</code></p>
  <p><strong>Workers AI:</strong> <code>${env.AI ? aiModel : "not bound"}</code></p>
  <hr>
  <p>Endpoints: <code>GET /api/health</code>, <code>GET /api/status?live=1</code>, <code>GET /api/logs</code>, <code>POST /api/command</code>, <code>POST /api/lcd</code>, <code>POST /api/ai</code>.</p>
</body>
</html>`,
      { headers: { "Content-Type": "text/html" } }
    );
  }
};
