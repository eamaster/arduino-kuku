// =====================================================================
// cloudflare/test_cloudflare_suite.mjs
// Comprehensive test suite for Kuku Cloudflare Worker & Dashboard
// Tests:
//   1. Telegram Bot Token & API verification (@Hesamagentbot)
//   2. Command parser & schema validation (all 16 commands & aliases)
//   3. MQTT 3.1.1 WebSocket binary packet encoder & broker connectivity
//   4. Cloudflare Worker fetch() handler simulation (REST API & Telegram Webhook)
//   5. Dashboard HTML integrity & DOM reference consistency
// =====================================================================

import assert from "node:assert";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));

// Read environment / dev.vars
const devVarsPath = path.join(__dirname, "worker", ".dev.vars");
let TELEGRAM_BOT_TOKEN = process.env.TELEGRAM_BOT_TOKEN;

if (!TELEGRAM_BOT_TOKEN && fs.existsSync(devVarsPath)) {
  const content = fs.readFileSync(devVarsPath, "utf8");
  for (const line of content.split("\n")) {
    const m = line.match(/^([A-Z_]+)\s*=\s*["']?([^"'\r\n]+)["']?/);
    if (m && m[1] === "TELEGRAM_BOT_TOKEN") {
      TELEGRAM_BOT_TOKEN = m[2].trim();
      break;
    }
  }
}

// Token must come from process.env.TELEGRAM_BOT_TOKEN or cloudflare/worker/.dev.vars (never hardcoded).

const DEVICE_ID = "kuku-hbi1pql3a2a84p2k";
const MQTT_WSS_URL = "wss://broker.emqx.io:8084/mqtt";
const COMMAND_TOPIC = `kuku/${DEVICE_ID}/command`;

let passed = 0;
let failed = 0;

function report(name, ok, err = null) {
  if (ok) {
    passed++;
    console.log(`  ✅ [PASS] ${name}`);
  } else {
    failed++;
    console.error(`  ❌ [FAIL] ${name}:`, err?.message || err);
  }
}

async function runTests() {
  console.log("==========================================================");
  console.log("  Kuku Cloudflare Architecture & Integration Test Suite");
  console.log("==========================================================\n");

  // -------------------------------------------------------------------
  // TEST SUITE 1: Telegram Bot API Verification
  // -------------------------------------------------------------------
  console.log("▶ [1/5] Testing Telegram Bot API Token & Connectivity...");
  if (!TELEGRAM_BOT_TOKEN) {
    console.log("  ⚠️ [SKIP] TELEGRAM_BOT_TOKEN not set in env or cloudflare/worker/.dev.vars; skipping live Telegram API check.");
  } else {
    try {
      const res = await fetch(`https://api.telegram.org/bot${TELEGRAM_BOT_TOKEN}/getMe`);
      const data = await res.json();
      assert.strictEqual(data.ok, true, "Telegram getMe failed: " + data.description);
      assert.strictEqual(data.result.is_bot, true, "Account is not a bot");
      console.log(`      Bot ID: ${data.result.id}, Username: @${data.result.username}, Name: "${data.result.first_name}"`);
      report(`Telegram Token Valid (@${data.result.username})`, true);
    } catch (e) {
      report("Telegram Token Valid", false, e);
    }

    try {
      const res = await fetch(`https://api.telegram.org/bot${TELEGRAM_BOT_TOKEN}/getWebhookInfo`);
      const data = await res.json();
      assert.strictEqual(data.ok, true, "Telegram getWebhookInfo failed");
      console.log(`      Current Webhook URL: "${data.result.url || "(none/polling mode)"}"`);
      report("Telegram Webhook Info Queried", true);
    } catch (e) {
      report("Telegram Webhook Info Queried", false, e);
    }
  }

  // -------------------------------------------------------------------
  // TEST SUITE 2: Command Parser & Schema Validation
  // -------------------------------------------------------------------
  console.log("\n▶ [2/5] Testing Command Parser (commands.js)...");
  const { resolveCommand, sanitizeLcdText } = await import("./worker/src/commands.js");

  const testCases = [
    { input: "robot on", expectedCmd: "robot", expectedMode: "auto", on: true },
    { input: "/on", expectedCmd: "robot", expectedMode: "auto", on: true },
    { input: "auto", expectedCmd: "robot", expectedMode: "auto", on: true },
    { input: "turn on robot", expectedCmd: "robot", expectedMode: "auto", on: true },
    { input: "robot off", expectedCmd: "robot", expectedMode: "off", on: false },
    { input: "/off", expectedCmd: "robot", expectedMode: "off", on: false },
    { input: "manual", expectedCmd: "robot", expectedMode: "manual" },
    { input: "fwd", expectedCmd: "robot", action: "fwd", ms: 1000 },
    { input: "/fwd 1500", expectedCmd: "robot", action: "fwd", ms: 1500 },
    { input: "back 800", expectedCmd: "robot", action: "back", ms: 800 },
    { input: "left", expectedCmd: "robot", action: "left", ms: 600 },
    { input: "right", expectedCmd: "robot", action: "right", ms: 600 },
    { input: "stop", expectedCmd: "robot", action: "stop" },
    { input: "span", expectedCmd: "robot", action: "span" },
    { input: "scan", expectedCmd: "robot", action: "span" },
    { input: "/scan", expectedCmd: "robot", action: "span" },
    { input: "center", expectedCmd: "robot", action: "center" },
    { input: "front", expectedCmd: "robot", action: "center" },
    { input: "speed 240", expectedCmd: "robot", speed: 240 },
    { input: "status", expectedCmd: "robot", action: "status" },
    { input: "wifiscan", expectedCmd: "wifiscan" },
    { input: "wifi \"MyHomeWiFi\" \"Secret123\"", expectedCmd: "wifi", ssid: "MyHomeWiFi", pass: "Secret123" },
    { input: "wifi reset", expectedCmd: "wifi", reset: true },
    { input: "say Ready to roll", expectedCmd: "say", text: "Ready to roll" },
    { input: "happy", emotion: "happy" },
    { input: "thinking", emotion: "thinking" },
    { input: "surprised", emotion: "surprised" },
    { input: "help", isHelp: true },
    { input: "/help", isHelp: true },
    { input: "?", isHelp: true }
  ];

  for (const tc of testCases) {
    try {
      const res = resolveCommand(tc.input);
      if (tc.isHelp) {
        assert.strictEqual(res.isHelp, true, `Expected isHelp for "${tc.input}"`);
        assert.ok(res.replyText.includes("Kuku Robot"), "Expected help text in reply");
      } else {
        assert.ok(res.payload, `Expected payload for "${tc.input}"`);
        assert.strictEqual(res.payload.v, 1, `Payload version must be 1 for "${tc.input}"`);
        if (tc.expectedCmd) assert.strictEqual(res.payload.cmd, tc.expectedCmd);
        if (tc.expectedMode) assert.strictEqual(res.payload.mode, tc.expectedMode);
        if (tc.action) assert.strictEqual(res.payload.action, tc.action);
        if (tc.ms) assert.strictEqual(res.payload.ms, tc.ms);
        if (tc.speed != null) assert.strictEqual(res.payload.speed, tc.speed);
        if (tc.emotion) assert.strictEqual(res.payload.emotion, tc.emotion);
        if (tc.text) assert.strictEqual(res.payload.text, tc.text);
        if (tc.ssid) assert.strictEqual(res.payload.ssid, tc.ssid);
        if (tc.pass != null) assert.strictEqual(res.payload.pass, tc.pass);
        if (tc.reset) assert.strictEqual(res.payload.reset, true);
      }
      report(`Command "${tc.input}" -> valid payload`, true);
    } catch (e) {
      report(`Command "${tc.input}"`, false, e);
    }
  }

  // 2b. LCD Text Sanitizer
  try {
    const cleaned = sanitizeLcdText("Hello\nKuku 🚀   123");
    assert.strictEqual(cleaned, "Hello|Kuku 123", `Unexpected sanitized LCD text: "${cleaned}"`);
    const capped = sanitizeLcdText("A".repeat(80));
    assert.ok(capped.length <= 48, "sanitizeLcdText must cap to 48 ASCII chars");
    report("sanitizeLcdText ASCII/line-break/48-char cap", true);
  } catch (e) {
    report("sanitizeLcdText", false, e);
  }

  // -------------------------------------------------------------------
  // TEST SUITE 3: MQTT over WebSocket (mqtt.js)
  // -------------------------------------------------------------------
  console.log("\n▶ [3/5] Testing MQTT 3.1.1 WebSocket Publisher & Snapshot (mqtt.js)...");
  const { publishMqttWss, publishMqttBatchWss, queryMqttSnapshot } = await import("./worker/src/mqtt.js");
  try {
    const testPayload = { v: 1, cmd: "robot", test: "cf_suite", t: Date.now() };
    const res = await publishMqttWss(MQTT_WSS_URL, COMMAND_TOPIC, testPayload, { timeoutMs: 7000 });
    assert.strictEqual(res.ok, true, "publishMqttWss did not return ok=true");
    console.log(`      MQTT WSS connected, CONNACKed, PUBLISHED and closed in ${res.durationMs}ms`);
    report(`MQTT WebSocket Publish to ${MQTT_WSS_URL}`, true);
  } catch (e) {
    report(`MQTT WebSocket Publish to ${MQTT_WSS_URL}`, false, e);
  }
  try {
    const snap = await queryMqttSnapshot(MQTT_WSS_URL, "kuku", DEVICE_ID, { waitMs: 900 });
    assert.strictEqual(snap.ok, true, "queryMqttSnapshot did not return ok=true");
    assert.strictEqual(typeof publishMqttBatchWss, "function", "publishMqttBatchWss must be exported");
    report("MQTT WebSocket queryMqttSnapshot", true);
  } catch (e) {
    report("MQTT WebSocket queryMqttSnapshot", false, e);
  }

  // -------------------------------------------------------------------
  // TEST SUITE 4: Cloudflare Worker Fetch Handler Simulation
  // -------------------------------------------------------------------
  console.log("\n▶ [4/5] Testing Cloudflare Worker fetch() Handler (index.js)...");
  const workerModule = await import("./worker/src/index.js");
  const worker = workerModule.default;

  const mockEnv = {
    DEVICE_ID,
    MQTT_WSS_URL,
    TOPIC_PREFIX: "kuku",
    TELEGRAM_BOT_TOKEN,
    CLOUDFLARE_ACCOUNT_ID: "767ce92674d0bd477eef696c995faf16",
    AI_MODEL: "@cf/meta/llama-3.3-70b-instruct-fp8-fast",
    AI: {
      run: async () => ({
        response: JSON.stringify({
          reply: "Kuku status nominal, centered servo and sent message to LCD.",
          command: "center",
          emotion: "happy",
          lcdText: "AI ONLINE|SERVO 90 DEG|ALL SYSTEMS OK"
        })
      })
    }
  };

  const mockCtx = {
    waitUntil: (p) => p.catch(() => {})
  };

  // 4a. Health Check
  try {
    const req = new Request("https://kuku-controller.workers.dev/api/health", { method: "GET" });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200, "Health endpoint must return 200");
    const json = await res.json();
    assert.strictEqual(json.status, "online");
    assert.strictEqual(json.deviceId, DEVICE_ID);
    assert.strictEqual(json.accountId, "767ce92674d0bd477eef696c995faf16");
    assert.strictEqual(json.aiConfigured, true, "Health must report aiConfigured=true when AI binding present");
    report("Worker GET /api/health", true);
  } catch (e) {
    report("Worker GET /api/health", false, e);
  }

  // 4b. REST API Command: POST /api/command
  try {
    const req = new Request("https://kuku-controller.workers.dev/api/command", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ action: "center" })
    });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200, "REST API must return 200");
    const json = await res.json();
    assert.strictEqual(json.ok, true);
    assert.strictEqual(json.topic, COMMAND_TOPIC);
    assert.strictEqual(json.payload.action, "center");
    report("Worker REST POST /api/command ({ action: 'center' })", true);
  } catch (e) {
    report("Worker REST POST /api/command", false, e);
  }

  // 4c. Telegram Webhook: Help command
  try {
    const req = new Request("https://kuku-controller.workers.dev/webhook", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        update_id: 100001,
        message: {
          message_id: 1,
          chat: { id: 999999999 },
          text: "/help"
        }
      })
    });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200, "Webhook must return 200");
    report("Worker Webhook Telegram /help", true);
  } catch (e) {
    report("Worker Webhook Telegram /help", false, e);
  }

  // 4d. Telegram Webhook: Motion command (fwd)
  try {
    const req = new Request("https://kuku-controller.workers.dev/webhook", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        update_id: 100002,
        message: {
          message_id: 2,
          chat: { id: 999999999 },
          text: "fwd 1200"
        }
      })
    });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200, "Webhook must return 200");
    report("Worker Webhook Telegram 'fwd 1200'", true);
  } catch (e) {
    report("Worker Webhook Telegram 'fwd 1200'", false, e);
  }

  // 4e. Direct LCD Endpoint: POST /api/lcd
  try {
    const req = new Request("https://kuku-controller.workers.dev/api/lcd", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ text: "HELLO|KUKU LCD", secs: 6, emotion: "happy" })
    });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200, "POST /api/lcd must return 200");
    const json = await res.json();
    assert.strictEqual(json.ok, true);
    assert.strictEqual(json.lcdText, "HELLO|KUKU LCD");
    assert.strictEqual(json.emotion, "happy");
    report("Worker POST /api/lcd", true);
  } catch (e) {
    report("Worker POST /api/lcd", false, e);
  }

  // 4f. Cloudflare Workers AI Endpoint: POST /api/ai (mocked AI binding, no physical dispatch in unit test)
  try {
    const req = new Request("https://kuku-controller.workers.dev/api/ai", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        prompt: "center servo and say AI online on lcd",
        telemetry: { mode: "manual", cm: 65, tempC: 29.4, lightPct: 40 },
        sendToLcd: true,
        fetchLive: false,
        dispatch: false
      })
    });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200, "POST /api/ai must return 200");
    const json = await res.json();
    assert.strictEqual(json.ok, true);
    assert.ok(json.executedPayloads.some((p) => p.cmd === "robot" && p.action === "center"), "AI must emit center command");
    assert.ok(json.executedPayloads.some((p) => p.emotion === "happy"), "AI must emit happy emotion");
    assert.ok(json.executedPayloads.some((p) => p.cmd === "say" && p.text === "AI ONLINE|SERVO 90 DEG|ALL SYSTEMS OK"), "AI must emit LCD say payload");
    report("Worker POST /api/ai (command + emotion + LCD)", true);
  } catch (e) {
    report("Worker POST /api/ai", false, e);
  }

  // 4g. Live Logs Endpoint: GET /api/logs
  try {
    const req = new Request("https://kuku-controller.workers.dev/api/logs?waitMs=600", { method: "GET" });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200, "GET /api/logs must return 200");
    const json = await res.json();
    assert.strictEqual(json.ok, true);
    report("Worker GET /api/logs", true);
  } catch (e) {
    report("Worker GET /api/logs", false, e);
  }

  // -------------------------------------------------------------------
  // TEST SUITE 5: Dashboard HTML & DOM Integrity
  // -------------------------------------------------------------------
  console.log("\n▶ [5/5] Testing Cloudflare Pages Dashboard (dashboard/index.html)...");
  try {
    const dashHtmlPath = path.join(__dirname, "dashboard", "index.html");
    assert.ok(fs.existsSync(dashHtmlPath), "dashboard/index.html must exist");
    const html = fs.readFileSync(dashHtmlPath, "utf8");

    // Required Elements Verification
    const requiredIds = [
      "radarCanvas",
      "readoutLeft",
      "readoutCenter",
      "readoutRight",
      "lcdTemp",
      "lcdLight",
      "lcdFace",
      "lcdBubble",
      "modeAutoBtn",
      "modeManualBtn",
      "modeOffBtn",
      "btnFwd",
      "btnBack",
      "btnLeft",
      "btnRight",
      "btnStop",
      "speedSlider",
      "speedVal",
      "metricDist",
      "metricIrPill",
      "metricTcrtPill",
      "metricTemp",
      "metricLight",
      "settingsModal",
      "cfgDeviceId",
      "cfgBrokerUrl",
      "btnWifiScan",
      "wifiApList",
      "wifiSsidInput",
      "wifiPassInput",
      "btnWifiConnect",
      "btnWifiReset",
      "handVideo",
      "handCanvas",
      "btnHandCamToggle",
      "btnHandFlipCam",
      "btnHandArm",
      "schemePostureBtn",
      "schemePositionBtn",
      "lcdSayInput",
      "btnSendLcd",
      "aiChatFeed",
      "aiPromptInput",
      "btnAiSend",
      "aiSyncLcdCheck",
      "liveLogStream",
      "btnClearLogs"
    ];

    for (const id of requiredIds) {
      assert.ok(html.includes(`id="${id}"`), `Missing required element ID="${id}" in dashboard`);
    }

    // Verify external mqtt.min.js (util-deprecate) is removed & native WebSocket MQTT client is present
    assert.ok(!html.includes("mqtt.min.js"), "Dashboard must NOT load external mqtt.min.js (avoids util-deprecate localStorage policy error)");
    assert.ok(!html.includes("util-deprecate"), "Dashboard must not contain util-deprecate");
    assert.ok(html.includes("KukuWsMqttClient"), "Dashboard must use native WebSocket MQTT 3.1.1 client");
    assert.ok(!html.includes("getElementById('modeBadge')"), "Buggy modeBadge reference must be fixed to robotModeBadge");
    assert.ok(html.includes("@mediapipe/tasks-vision"), "Dashboard must include MediaPipe HandLandmarker");

    // Verify Radar drawing logic
    assert.ok(html.includes("drawRadar"), "Dashboard must contain drawRadar() logic");
    assert.ok(html.includes("45"), "Dashboard radar must reference 45 deg safe angle");
    assert.ok(html.includes("135"), "Dashboard radar must reference 135 deg safe angle");

    report("Dashboard HTML & DOM Element Integrity", true);
  } catch (e) {
    report("Dashboard HTML & DOM Element Integrity", false, e);
  }

  // -------------------------------------------------------------------
  // SUMMARY
  // -------------------------------------------------------------------
  console.log("\n==========================================================");
  console.log(`  TEST RESULTS: ${passed} PASSED, ${failed} FAILED (Total: ${passed + failed})`);
  console.log("==========================================================");

  if (failed > 0) {
    process.exit(1);
  } else {
    console.log("  🎉 ALL TESTS PASSED SUCCESSFULLY!\n");
    process.exit(0);
  }
}

runTests().catch((err) => {
  console.error("Fatal test runner error:", err);
  process.exit(1);
});

