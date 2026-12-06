// =====================================================================
// cloudflare/worker/src/index.js
// Cloudflare Worker: Serverless Telegram Bot Webhook & REST API for Kuku
// =====================================================================

import { publishMqttWss } from "./mqtt.js";
import { resolveCommand } from "./commands.js";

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
    const botToken = env.TELEGRAM_BOT_TOKEN;
    const commandTopic = `${env.TOPIC_PREFIX || "kuku"}/${env.DEVICE_ID}/command`;
    const publish = payload => publishMqttWss(env.MQTT_WSS_URL, commandTopic, payload, {
      username: env.MQTT_USER, password: env.MQTT_PASSWORD
    });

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
    if (request.method === "GET" && ["/api/health", "/api/status"].includes(url.pathname)) {
      return new Response(
        JSON.stringify({
          status: "online",
          service: "kuku-cloudflare-controller",
          timestamp: new Date().toISOString()
        }),
        { headers: corsHeaders }
      );
    }

    if (request.method === "GET" && url.pathname === "/") {
      return new Response("Kuku Cloudflare Controller");
    }
    const command = url.pathname === "/api/command";
    const webhook = ["/", "/webhook", "/api/telegram"].includes(url.pathname);
    if (request.method !== "POST" || !(command || webhook)) return new Response("Not found", { status: 404 });

    const authorized = command
      ? env.COMMAND_TOKEN && request.headers.get("Authorization") === `Bearer ${env.COMMAND_TOKEN}`
      : env.TELEGRAM_WEBHOOK_SECRET && request.headers.get("X-Telegram-Bot-Api-Secret-Token") === env.TELEGRAM_WEBHOOK_SECRET;
    if (!authorized) return new Response("Forbidden", { status: 403, headers: corsHeaders });
    if (!env.DEVICE_ID || !env.MQTT_WSS_URL?.startsWith("wss://") || !env.MQTT_USER || !env.MQTT_PASSWORD) {
      return new Response("Controller configuration incomplete", { status: 503, headers: corsHeaders });
    }

    // 2. Direct REST API Command: POST /api/command
    if (command) {
      try {
        const body = await request.json();
        let payloadToPublish = null;

        // If body has direct action (e.g. { action: "fwd", ms: 1000 })
        if (body.v === 1 && (body.cmd || body.emotion)) {
          payloadToPublish = body;
        } else if (body.action) {
          const resolved = resolveCommand(`${body.action} ${body.ms || ""}`);
          payloadToPublish = resolved.payload;
        } else if (body.text) {
          // Natural language or slash command (e.g. { text: "robot on" })
          const resolved = resolveCommand(body.text);
          payloadToPublish = resolved.payload;
        }

        if (!payloadToPublish) {
          return new Response(
            JSON.stringify({ ok: false, error: "Invalid command format or unsupported action" }),
            { status: 400, headers: corsHeaders }
          );
        }

        const res = await publish(payloadToPublish);
        return new Response(
          JSON.stringify({
            ok: true,
            topic: commandTopic,
            durationMs: res.durationMs
          }),
          { headers: corsHeaders }
        );
      } catch (err) {
        return new Response(
          JSON.stringify({ ok: false, error: "Failed to process command" }),
          { status: 500, headers: corsHeaders }
        );
      }
    }

    // 3. Telegram Webhook: POST /webhook or POST /api/telegram (or POST /)
    if (webhook) {
      try {
        const update = await request.json();
        const msg = update.message || update.edited_message;

        if (!msg || !msg.text) {
          return new Response("OK", { status: 200 });
        }

        const chatId = msg.chat.id;
        const owner = env.TELEGRAM_CHAT_ID;
        if (!owner || msg.chat.type !== "private" || String(chatId) !== owner || String(msg.from?.id) !== owner) {
          return new Response("Forbidden", { status: 403 });
        }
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
              await publish(resolved.payload);
              await sendTelegramReply(botToken, chatId, `✅ ${resolved.replyText}`);
            } catch (err) {
              await sendTelegramReply(botToken, chatId, "⚠️ Command delivery failed");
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
