// =====================================================================
// cloudflare/worker/src/index.js
// Cloudflare Worker: Serverless Telegram Bot Webhook & REST API for Kuku
// =====================================================================

import { publishMqttWss } from "./mqtt.js";
import { resolveCommand, HELP_TEXT } from "./commands.js";

// Safe fallbacks if environment variables are not bound
const DEFAULT_DEVICE_ID = "kuku-hbi1pql3a2a84p2k";
const DEFAULT_MQTT_WSS = "wss://broker.emqx.io:8084/mqtt";
const DEFAULT_TOPIC_PREFIX = "kuku";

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

    // 1. Health / Status check: GET /api/health or GET /api/status
    if (url.pathname === "/api/health" || url.pathname === "/api/status") {
      return new Response(
        JSON.stringify({
          status: "online",
          service: "kuku-cloudflare-controller",
          accountId: env.CLOUDFLARE_ACCOUNT_ID || "767ce92674d0bd477eef696c995faf16",
          deviceId,
          brokerWss: mqttWss,
          commandTopic,
          telegramBotConfigured: Boolean(botToken),
          timestamp: new Date().toISOString()
        }),
        { headers: corsHeaders }
      );
    }

    // 2. Direct REST API Command: POST /api/command
    if (url.pathname === "/api/command" && request.method === "POST") {
      try {
        const body = await request.json();
        let payloadToPublish = null;

        // If body has direct action (e.g. { action: "fwd", ms: 1000 })
        if (body.action) {
          const resolved = resolveCommand(`${body.action} ${body.ms || ""}`);
          payloadToPublish = resolved.payload || {
            v: 1,
            cmd: "robot",
            mode: "manual",
            action: body.action,
            ms: body.ms || 1000
          };
        } else if (body.text) {
          // Natural language or slash command (e.g. { text: "robot on" })
          const resolved = resolveCommand(body.text);
          payloadToPublish = resolved.payload;
        } else if (body.v && (body.cmd || body.emotion)) {
          // Pre-formatted Kuku JSON payload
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

    // 3. Telegram Webhook: POST /webhook or POST /api/telegram (or POST /)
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

        // If Help or unknown non-command
        if (resolved.isHelp || !resolved.payload) {
          await sendTelegramReply(botToken, chatId, resolved.replyText || "❓ Unknown command. Send `help` for options.");
          return new Response("OK", { status: 200 });
        }

        // Publish to MQTT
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
  <hr>
  <p>Use the Telegram Bot or Cloudflare Pages Dashboard to monitor and control your robot.</p>
</body>
</html>`,
      { headers: { "Content-Type": "text/html" } }
    );
  }
};

