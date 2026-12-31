// =====================================================================
// cloudflare/test_cloudflare_suite.mjs
// Comprehensive test suite for Kuku Cloudflare Worker & Dashboard
// Tests:
//   1. Telegram Bot Token & API verification (skips cleanly if unreachable)
//   2. Command parser, LM35 calibration & LCD sanitizer validation
//   3. MQTT 3.1.1 WebSocket binary encoder, publisher & snapshot client
//   4. Cloudflare Worker fetch() handler (PR #1 auth gates + AI + LCD + Logs)
//   5. Dashboard HTML integrity, JS syntax check & DOM ID consistency
// =====================================================================

import assert from "node:assert";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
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
  // TEST SUITE 1: Telegram Bot API Verification (optional if network blocks)
  // -------------------------------------------------------------------
  console.log("▶ [1/5] Testing Telegram Bot API Token & Connectivity...");
  if (!TELEGRAM_BOT_TOKEN) {
    console.log("  ⚠️ [SKIP] TELEGRAM_BOT_TOKEN not set; skipping live Telegram check.");
  } else {
    try {
      const res = await fetch(`https://api.telegram.org/bot${TELEGRAM_BOT_TOKEN}/getMe`, {
        signal: AbortSignal.timeout(4000)
      });
      if (res.status === 401) throw new Error("Telegram bot token unauthorized (401)");
      const data = await res.json();
      assert.strictEqual(data.ok, true, "Telegram getMe failed: " + data.description);
      assert.strictEqual(data.result.is_bot, true, "Account is not a bot");
      report(`Telegram Token Valid (@${data.result.username})`, true);
    } catch (e) {
      const code = e?.cause?.code || e?.name || "";
      if (e?.name === "TimeoutError" || /TIMEOUT|ECONNRESET|ENOTFOUND|EAI_AGAIN/i.test(code) || e?.message === "fetch failed") {
        console.log(`  ⚠️ [SKIP] api.telegram.org unreachable from this host (${code || e.message}).`);
      } else {
        report("Telegram Token Valid", false, e);
      }
    }
  }

  // -------------------------------------------------------------------
  // TEST SUITE 2: Command Parser, LM35 Calibration & LCD Sanitizer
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
    { input: "temp", expectedCmd: "temp" },
    { input: "caltemp 24.5", expectedCmd: "temp", actualDeci: 245 },
    { input: "temp offset -4.5", expectedCmd: "temp", offsetDeci: -45 },
    { input: "temp reset", expectedCmd: "temp", reset: true },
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
        if (tc.actualDeci != null) assert.strictEqual(res.payload.actualDeci, tc.actualDeci);
        if (tc.offsetDeci != null) assert.strictEqual(res.payload.offsetDeci, tc.offsetDeci);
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
  // TEST SUITE 3: MQTT over WebSocket (mqtt.js) with Mock Socket
  // -------------------------------------------------------------------
  console.log("\n▶ [3/5] Testing MQTT 3.1.1 WebSocket Publisher & Framing (mqtt.js)...");
  const { publishMqttWss, publishMqttBatchWss, queryMqttSnapshot, encodeRemainingLength, makeConnectPacket } = await import("./worker/src/mqtt.js");
  const published = [];
  const origWebSocket = globalThis.WebSocket;
  globalThis.WebSocket = class MockSocket {
    constructor(url) {
      assert.ok(url.startsWith("wss://"), "WebSocket URL must use wss://");
      queueMicrotask(() => this.onopen?.());
    }
    send(bytes) {
      published.push(bytes);
      const t = bytes[0] & 0xf0;
      if (t === 0x10) {
        queueMicrotask(() => this.onmessage?.({ data: new Uint8Array([0x20, 0x02, 0x00, 0x00]).buffer }));
      } else if (t === 0x80) {
        queueMicrotask(() => this.onmessage?.({ data: new Uint8Array([0x90, 0x03, 0x00, 0x01, 0x00]).buffer }));
      }
    }
    close() {}
  };

  try {
    assert.ok(Array.isArray(encodeRemainingLength(300)));
    assert.ok(makeConnectPacket("cid", "u", "p")[0] === 0x10);
    const res = await publishMqttWss(MQTT_WSS_URL, COMMAND_TOPIC, { v: 1, cmd: "robot", action: "center" });
    assert.strictEqual(res.ok, true);
    const batch = await publishMqttBatchWss(MQTT_WSS_URL, COMMAND_TOPIC, [{ v: 1, emotion: "happy" }, { v: 1, cmd: "say", text: "HI" }], { gapMs: 1 });
    assert.strictEqual(batch.count, 2);
    const snap = await queryMqttSnapshot(MQTT_WSS_URL, "kuku", DEVICE_ID, { waitMs: 420 });
    assert.strictEqual(snap.ok, true);
    report("MQTT WSS encode/publish/batch/snapshot (mocked)", true);
  } catch (e) {
    report("MQTT WSS encode/publish/batch/snapshot", false, e);
  }

  // -------------------------------------------------------------------
  // TEST SUITE 4: Cloudflare Worker Fetch Handler (PR #1 Security + AI/LCD)
  // -------------------------------------------------------------------
  console.log("\n▶ [4/5] Testing Cloudflare Worker fetch() Handler (index.js)...");
  const worker = (await import("./worker/src/index.js")).default;
  const mockEnv = {
    DEVICE_ID,
    MQTT_WSS_URL,
    TOPIC_PREFIX: "kuku",
    MQTT_USER: "test-user",
    MQTT_PASSWORD: "test-password",
    COMMAND_TOKEN: "test-command",
    TELEGRAM_WEBHOOK_SECRET: "test-hook",
    TELEGRAM_CHAT_ID: "999999999",
    TELEGRAM_BOT_TOKEN: "test-bot",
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
  const mockCtx = { waitUntil: (p) => p.catch(() => {}) };

  try {
    const before = published.length;
    for (const [route, headers, env, status] of [
      ["/api/command", {}, mockEnv, 403],
      ["/api/command", { Authorization: "Bearer " }, { ...mockEnv, COMMAND_TOKEN: "" }, 403],
      ["/api/command", { Authorization: "Bearer test-command" }, { ...mockEnv, MQTT_PASSWORD: "" }, 503],
      ["/api/ai", {}, mockEnv, 403],
      ["/api/lcd", {}, mockEnv, 403],
      ["/webhook", {}, mockEnv, 403],
      ["/webhook", { "X-Telegram-Bot-Api-Secret-Token": mockEnv.TELEGRAM_WEBHOOK_SECRET }, mockEnv, 403],
      ["/other", {}, mockEnv, 404]
    ]) {
      const req = new Request("https://controller.invalid" + route, {
        method: "POST",
        headers,
        body: JSON.stringify({ message: { text: "center", chat: { id: 1, type: "private" }, from: { id: 1 } } })
      });
      assert.strictEqual((await worker.fetch(req, env, mockCtx)).status, status, `${route} expected ${status}`);
    }
    assert.strictEqual(published.length, before, "Rejected requests must not publish MQTT");
    report("Worker PR #1 auth gates reject unauthorized requests", true);
  } catch (e) {
    report("Worker PR #1 auth gates", false, e);
  }

  try {
    const res = await worker.fetch(new Request("https://kuku-controller.workers.dev/api/health"), mockEnv, mockCtx);
    assert.strictEqual(res.status, 200);
    const json = await res.json();
    assert.strictEqual(json.status, "online");
    assert.strictEqual(json.aiConfigured, true);
    assert.ok(!("deviceId" in json), "Public health must omit deviceId");
    assert.ok(!("accountId" in json), "Public health must omit accountId");
    report("Worker GET /api/health", true);
  } catch (e) {
    report("Worker GET /api/health", false, e);
  }

  try {
    const req = new Request("https://kuku-controller.workers.dev/api/command", {
      method: "POST",
      headers: { Authorization: `Bearer ${mockEnv.COMMAND_TOKEN}` },
      body: JSON.stringify({ action: "center" })
    });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200);
    const json = await res.json();
    assert.strictEqual(json.ok, true);
    assert.strictEqual(json.topic, COMMAND_TOPIC);
    assert.strictEqual(json.payload.action, "center");
    report("Worker POST /api/command ({ action: 'center' })", true);
  } catch (e) {
    report("Worker POST /api/command", false, e);
  }

  try {
    const req = new Request("https://kuku-controller.workers.dev/api/lcd", {
      method: "POST",
      headers: { Authorization: `Bearer ${mockEnv.COMMAND_TOKEN}` },
      body: JSON.stringify({ text: "HELLO|KUKU LCD", secs: 6, emotion: "happy" })
    });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200);
    const json = await res.json();
    assert.strictEqual(json.ok, true);
    assert.strictEqual(json.lcdText, "HELLO|KUKU LCD");
    assert.strictEqual(json.emotion, "happy");
    report("Worker POST /api/lcd", true);
  } catch (e) {
    report("Worker POST /api/lcd", false, e);
  }

  try {
    const req = new Request("https://kuku-controller.workers.dev/api/ai", {
      method: "POST",
      headers: { Authorization: `Bearer ${mockEnv.COMMAND_TOKEN}` },
      body: JSON.stringify({
        prompt: "center servo and say AI online on lcd",
        telemetry: { mode: "manual", cm: 65, tempC: 24.0, rawTempC: 29.2, tempCalC: -5.2, lightPct: 40 },
        sendToLcd: true,
        fetchLive: false,
        dispatch: false
      })
    });
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200);
    const json = await res.json();
    assert.strictEqual(json.ok, true);
    assert.ok(json.executedPayloads.some((p) => p.cmd === "robot" && p.action === "center"));
    assert.ok(json.executedPayloads.every((p) => !String(p.id || "").startsWith("ai-")), "Must use cf- prefix, never ai- (reserved for advisor.js)");
    assert.ok(json.executedPayloads.some((p) => p.emotion === "happy"));
    assert.ok(json.executedPayloads.some((p) => p.cmd === "say" && p.text === "AI ONLINE|SERVO 90 DEG|ALL SYSTEMS OK"));
    report("Worker POST /api/ai (command + emotion + LCD + cf- prefix)", true);
  } catch (e) {
    report("Worker POST /api/ai", false, e);
  }

  try {
    const req = new Request("https://kuku-controller.workers.dev/api/logs?waitMs=420");
    const res = await worker.fetch(req, mockEnv, mockCtx);
    assert.strictEqual(res.status, 200);
    const json = await res.json();
    assert.strictEqual(json.ok, true);
    report("Worker GET /api/logs", true);
  } catch (e) {
    report("Worker GET /api/logs", false, e);
  }

  globalThis.WebSocket = origWebSocket;

  // -------------------------------------------------------------------
  // TEST SUITE 5: Dashboard HTML, JS Syntax & DOM Integrity
  // -------------------------------------------------------------------
  console.log("\n▶ [5/5] Testing Cloudflare Pages Dashboard (dashboard/index.html)...");
  try {
    const dashHtmlPath = path.join(__dirname, "dashboard", "index.html");
    const html = fs.readFileSync(dashHtmlPath, "utf8");
    assert.ok(!html.includes("<<<<<<<"), "Dashboard must not contain merge conflict markers");

    const requiredIds = [
      "radarCanvas", "readoutLeft", "readoutCenter", "readoutRight",
      "lcdTemp", "lcdLight", "lcdFace", "lcdBubble",
      "modeAutoBtn", "modeManualBtn", "modeOffBtn",
      "btnFwd", "btnBack", "btnLeft", "btnRight", "btnStop",
      "speedSlider", "speedVal",
      "metricDist", "metricIrPill", "metricTcrtPill", "metricTemp", "metricTempMeta", "metricLight",
      "tempCalInput", "btnTempCal", "btnTempReset",
      "settingsModal", "cfgDeviceId", "cfgBrokerUrl", "mqttUser", "mqttPass", "commandToken",
      "btnWifiScan", "wifiApList", "wifiSsidInput", "wifiPassInput", "btnWifiConnect", "btnWifiReset",
      "handVideo", "handCanvas", "btnHandCamToggle", "btnHandFlipCam", "btnHandArm",
      "schemePostureBtn", "schemePositionBtn",
      "lcdSayInput", "btnSendLcd",
      "aiChatFeed", "aiPromptInput", "btnAiSend", "aiSyncLcdCheck",
      "liveLogStream", "btnClearLogs"
    ];

    for (const id of requiredIds) {
      assert.ok(html.includes(`id="${id}"`), `Missing required element ID="${id}" in dashboard`);
    }

    assert.ok(!html.includes("mqtt.min.js"), "Dashboard must NOT load external mqtt.min.js");
    assert.ok(!html.includes("util" + "-deprecate"), "Dashboard must not reference restricted package");
    assert.ok(html.includes("KukuWsMqttClient"), "Dashboard must use native WebSocket MQTT 3.1.1 client");
    assert.ok(html.includes("DEFAULT_CONFIG"), "Dashboard must define DEFAULT_CONFIG single source of truth");
    assert.ok(html.includes("resetSettingsDefaults"), "Dashboard must include resetSettingsDefaults()");
    assert.ok(!html.includes("getElementById('modeBadge')"), "Buggy modeBadge reference must be fixed");
    assert.ok(html.includes("@mediapipe/tasks-vision"), "Dashboard must include MediaPipe HandLandmarker");

    // Syntax-check inline JavaScript
    const inlineJs = html.split("<script>").at(-1).split("</script>")[0];
    new vm.Script(inlineJs, { filename: "dashboard/index.html" });
    report("Dashboard HTML, DOM IDs & JS syntax check", true);

    // Behavioral regression tests: safeStorage empty-string fallback & live packet clearing OFFLINE
    const elems = new Map();
    const getEl = (id) => {
      if (!elems.has(id)) {
        elems.set(id, {
          id,
          textContent: "",
          className: "",
          value: "",
          innerHTML: "",
          scrollTop: 0,
          scrollHeight: 0,
          dataset: {},
          classList: { toggle() {}, add() {}, remove() {} },
          addEventListener() {},
          appendChild() {},
          getBoundingClientRect: () => ({ width: 300, height: 180 }),
          getContext: () => ({ clearRect() {}, beginPath() {}, arc() {}, fill() {}, stroke() {}, moveTo() {}, lineTo() {}, fillText() {}, save() {}, restore() {}, strokeRect() {} })
        });
      }
      return elems.get(id);
    };
    const fakeStore = new Map([
      ["kuku_deviceId", "   "],
      ["kuku_brokerUrl", ""],
      ["kuku_workerUrl", ""]
    ]);
    const sandbox = {
      console: { log() {}, error() {}, warn() {} },
      setTimeout: () => 0,
      clearTimeout() {},
      setInterval: () => 0,
      clearInterval() {},
      requestAnimationFrame: () => 0,
      cancelAnimationFrame() {},
      performance: { now: () => 0 },
      TextEncoder,
      TextDecoder,
      Map,
      Set,
      Date,
      Math,
      JSON,
      Boolean,
      Number,
      String,
      Array,
      Object,
      Error,
      Uint8Array,
      ArrayBuffer,
      fetch: async () => ({ ok: true, json: async () => ({}) }),
      WebSocket: class NoopWs { constructor() {} send() {} close() {} },
      document: {
        getElementById: getEl,
        querySelectorAll: () => [],
        createElement: (tag) => getEl(`_dyn_${tag}_${Math.random()}`),
        activeElement: { tagName: "BODY" }
      },
      window: {
        devicePixelRatio: 1,
        addEventListener() {},
        localStorage: {
          getItem: (k) => (fakeStore.has(k) ? fakeStore.get(k) : null),
          setItem: (k, v) => fakeStore.set(k, String(v))
        }
      }
    };
    sandbox.localStorage = sandbox.window.localStorage;
    vm.createContext(sandbox);
    vm.runInContext(inlineJs, sandbox, { filename: "dashboard/index.html" });
    vm.runInContext("globalThis.__cfg = config; globalThis.__def = DEFAULT_CONFIG; globalThis.__handle = handleIncomingMqtt; globalThis.__safe = safeStorage;", sandbox);

    assert.strictEqual(sandbox.__cfg.deviceId, sandbox.__def.deviceId, "Empty/whitespace kuku_deviceId must fall back to DEFAULT_CONFIG");
    assert.strictEqual(sandbox.__cfg.brokerUrl, sandbox.__def.brokerUrl, "Empty kuku_brokerUrl must fall back to DEFAULT_CONFIG");
    assert.strictEqual(sandbox.__cfg.workerUrl, sandbox.__def.workerUrl, "Empty kuku_workerUrl must fall back to DEFAULT_CONFIG");
    assert.strictEqual(sandbox.__safe.get("kuku_workerUrl", "https://fallback.invalid"), "https://fallback.invalid", "safeStorage.get must ignore empty string when fallback is non-empty");
    report("Dashboard safeStorage empty-string fallback -> DEFAULT_CONFIG", true);

    // Retained LWT offline -> live telemetry packet clears OFFLINE & badge disconnected
    sandbox.__handle(`kuku/${sandbox.__def.deviceId}/status`, { v: 1, status: "offline" }, { retain: true });
    assert.strictEqual(getEl("currentModeText").textContent, "OFFLINE");
    assert.strictEqual(getEl("robotModeBadge").className, "badge disconnected");
    sandbox.__handle(`kuku/${sandbox.__def.deviceId}/telemetry`, { v: 1, mode: "manual", cm: 42 }, { retain: true });
    assert.strictEqual(getEl("robotModeBadge").className, "badge disconnected", "Retained telemetry alone must not override retained offline LWT");
    sandbox.__handle(`kuku/${sandbox.__def.deviceId}/telemetry`, { v: 1, mode: "manual", cm: 42 }, { retain: false });
    assert.strictEqual(getEl("robotModeBadge").className, "badge connected", "Live telemetry must mark robotModeBadge connected");
    assert.strictEqual(getEl("currentModeText").textContent, "MANUAL", "Live telemetry must replace OFFLINE with mode");
    report("Dashboard live telemetry clears stale retained OFFLINE state", true);
  } catch (e) {
    report("Dashboard HTML & DOM Element Integrity", false, e);
  }

  console.log("\n==========================================================");
  console.log(`  TEST RESULTS: ${passed} PASSED, ${failed} FAILED (Total: ${passed + failed})`);
  console.log("==========================================================");

  process.exit(failed > 0 ? 1 : 0);
}

runTests().catch((err) => {
  console.error("Fatal test runner error:", err);
  process.exit(1);
});
