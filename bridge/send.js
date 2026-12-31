#!/usr/bin/env node
'use strict';

const mqtt = require('mqtt');
const {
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
} = require('./config');

const T = topics(DEVICE_ID);

function printUsage(exitCode = 0) {
  console.log(`
Kuku Host CLI (Device: ${DEVICE_ID} | Broker: ${new URL(MQTT_URL).host})

Usage:
  node send.js <emotion> [ttl_secs]
  node send.js emotion <name> [ttl_secs]
  node send.js say "<text>" [secs]
  node send.js robot <on|off|auto|manual|status|${ROBOT_ACTIONS.join('|')}> [speed N] [ms N]
  node send.js temp [cal <actualC>|offset <offsetC>|reset]
  node send.js light
  node send.js buzz [freq_hz] [ms]
  node send.js alert <tempC>
  node send.js autosleep <on|off> [pct]
  node send.js ir [status|on|off] [sens 1..6] [react on|off] [test carrier|led|stop]
  node send.js health [hang|espreset|nrf|lm35|ldr]
  node send.js wifiscan
  node send.js wifi <ssid|reset> [pass]
  node send.js scan <on|off> [secs]
  node send.js scanreport
  node send.js raw '<json>'
  node send.js watch

Valid emotions: ${VALID_EMOTIONS.join(', ')}
`);
  process.exit(exitCode);
}

const args = process.argv.slice(2);
if (args.length === 0 || args[0] === '--help' || args[0] === '-h' || args[0] === 'help') {
  printUsage(args.length === 0 ? 1 : 0);
}

const sub = args[0].toLowerCase().trim();

if (sub === 'watch') {
  const client = mqtt.connect(MQTT_URL, {
    username: MQTT_USER,
    password: MQTT_PASSWORD,
    clientId: makeClientId('watch'),
    clean: true,
  });
  client.on('connect', () => {
    console.log(`[WATCH] Connected to ${new URL(MQTT_URL).host} — subscribed to ${T.all} (Ctrl+C to stop)`);
    client.subscribe(T.all);
  });
  client.on('message', (topic, msg, pkt) => {
    const tag = pkt.retain ? ' [retained]' : '';
    console.log(`[${new Date().toISOString()}] ${topic}${tag}: ${topic === T.command ? "[command]" : msg.toString()}`);
  });
  client.on('error', (err) => console.error('[WATCH] MQTT error:', err.message));
  return;
}

const reqId = `cli-${Date.now().toString(36)}`;
let payload = null;
let replyTopic = T.event;
let timeoutMs = 8000;
let multiPart = null; // 'wifiscan' | 'scanreport'

function resolveEmotion(raw) {
  const k = String(raw || '').toLowerCase().trim();
  const mapped = EMOTION_ALIASES[k] || k;
  return VALID_EMOTIONS.includes(mapped) ? mapped : null;
}

if (sub === 'emotion') {
  const em = resolveEmotion(args[1]);
  if (!em) printUsage(1);
  payload = { v: CMD_VERSION, id: reqId, emotion: em };
  const ttl = args[2] ? parseInt(args[2], 10) : 0;
  if (ttl > 0) payload.ttl = ttl;
} else if (resolveEmotion(sub)) {
  const em = resolveEmotion(sub);
  payload = { v: CMD_VERSION, id: reqId, emotion: em };
  const ttl = args[1] ? parseInt(args[1], 10) : 0;
  if (ttl > 0) payload.ttl = ttl;
} else if (sub === 'say') {
  const text = args[1];
  if (!text) printUsage(1);
  payload = { v: CMD_VERSION, id: reqId, cmd: 'say', text: String(text).slice(0, 48) };
  if (args[2] != null) payload.secs = Math.max(2, Math.min(120, parseInt(args[2], 10) || 10));
} else if (sub === 'robot') {
  const act = (args[1] || 'status').toLowerCase();
  let speed;
  let ms;
  for (let i = 2; i < args.length; i++) {
    if (args[i] === 'speed' && args[i + 1] != null) speed = parseInt(args[++i], 10);
    else if (args[i] === 'ms' && args[i + 1] != null) ms = parseInt(args[++i], 10);
  }
  if (act === 'on' || act === 'auto') {
    payload = { v: CMD_VERSION, id: reqId, cmd: 'robot', on: true, mode: 'auto' };
  } else if (act === 'off') {
    payload = { v: CMD_VERSION, id: reqId, cmd: 'robot', on: false, mode: 'off' };
  } else if (act === 'manual') {
    payload = { v: CMD_VERSION, id: reqId, cmd: 'robot', mode: 'manual' };
  } else if (act === 'status') {
    payload = { v: CMD_VERSION, id: reqId, cmd: 'robot' };
  } else if (act === 'speed' && args[2] != null) {
    const sp = parseInt(args[2], 10);
    if (Number.isNaN(sp)) printUsage(1);
    payload = { v: CMD_VERSION, id: reqId, cmd: 'robot', speed: Math.max(0, Math.min(255, sp)) };
  } else if (ROBOT_ACTIONS.includes(act)) {
    payload = { v: CMD_VERSION, id: reqId, cmd: 'robot', mode: 'manual', action: act };
    if (speed != null && !Number.isNaN(speed)) payload.speed = Math.max(0, Math.min(255, speed));
    if (ms != null && !Number.isNaN(ms)) payload.ms = Math.max(0, Math.min(60000, ms));
    if (act === 'scan' || act === 'span') timeoutMs = 15000;
  } else {
    printUsage(1);
  }
} else if (sub === 'temp') {
  payload = { v: CMD_VERSION, id: reqId, cmd: 'temp' };
  const tMode = (args[1] || '').toLowerCase();
  if (tMode === 'reset') {
    payload.reset = true;
  } else if (tMode === 'cal' && args[2] != null) {
    const actual = parseFloat(args[2]);
    if (Number.isNaN(actual) || actual < -10 || actual > 60) printUsage(1);
    payload.actualDeci = Math.round(actual * 10);
  } else if (tMode === 'offset' && args[2] != null) {
    const off = parseFloat(args[2]);
    if (Number.isNaN(off) || off < -25 || off > 25) printUsage(1);
    payload.offsetDeci = Math.round(off * 10);
  } else if (args[1] != null) {
    printUsage(1);
  }
} else if (sub === 'light') {
  payload = { v: CMD_VERSION, id: reqId, cmd: 'light' };
} else if (sub === 'buzz') {
  payload = { v: CMD_VERSION, id: reqId, cmd: 'buzz' };
  if (args[1] != null) payload.freq = Math.max(50, Math.min(10000, parseInt(args[1], 10) || 2000));
  if (args[2] != null) payload.ms = Math.max(10, Math.min(3000, parseInt(args[2], 10) || 200));
} else if (sub === 'alert') {
  const tempC = parseInt(args[1], 10);
  if (Number.isNaN(tempC) || tempC < 0 || tempC > 100) printUsage(1);
  payload = { v: CMD_VERSION, id: reqId, cmd: 'alert', tempC };
} else if (sub === 'autosleep') {
  const mode = (args[1] || '').toLowerCase();
  if (mode !== 'on' && mode !== 'off') printUsage(1);
  payload = { v: CMD_VERSION, id: reqId, cmd: 'autosleep', on: mode === 'on' };
  if (args[2] != null) payload.pct = Math.max(1, Math.min(90, parseInt(args[2], 10) || 10));
} else if (sub === 'ir') {
  payload = { v: CMD_VERSION, id: reqId, cmd: 'ir' };
  for (let i = 1; i < args.length; i++) {
    const tok = args[i].toLowerCase();
    if (tok === 'on' || tok === 'off') payload.on = tok === 'on';
    else if (tok === 'status') { /* query only */ }
    else if (tok === 'sens' && args[i + 1] != null) payload.sens = Math.max(1, Math.min(6, parseInt(args[++i], 10) || 2));
    else if (tok === 'react' && args[i + 1] != null) payload.react = args[++i].toLowerCase() === 'on';
    else if (tok === 'test' && args[i + 1] != null) payload.test = args[++i].toLowerCase();
  }
} else if (sub === 'health') {
  payload = { v: CMD_VERSION, id: reqId, cmd: 'health' };
  replyTopic = T.health;
  if (args[1]) {
    payload.test = args[1].toLowerCase();
    if (payload.test === 'hang') replyTopic = T.event;
  }
} else if (sub === 'wifiscan') {
  payload = { v: CMD_VERSION, id: reqId, cmd: 'wifiscan' };
  timeoutMs = 18000;
  multiPart = 'wifiscan';
} else if (sub === 'wifi') {
  const ssid = args[1];
  if (!ssid) printUsage(1);
  if (ssid.toLowerCase() === 'reset') {
    payload = { v: CMD_VERSION, id: reqId, cmd: 'wifi', reset: true };
  } else {
    payload = { v: CMD_VERSION, id: reqId, cmd: 'wifi', ssid: String(ssid).slice(0, 32), pass: args[2] != null ? String(args[2]).slice(0, 64) : '' };
  }
} else if (sub === 'scan') {
  const mode = (args[1] || 'on').toLowerCase();
  if (mode !== 'on' && mode !== 'off') printUsage(1);
  payload = { v: CMD_VERSION, id: reqId, cmd: 'scan', on: mode === 'on' };
  if (args[2] != null) payload.secs = Math.max(5, Math.min(600, parseInt(args[2], 10) || 60));
} else if (sub === 'scanreport') {
  payload = { v: CMD_VERSION, id: reqId, cmd: 'scanreport' };
  multiPart = 'scanreport';
} else if (sub === 'raw') {
  if (!args[1]) printUsage(1);
  try {
    payload = JSON.parse(args[1]);
  } catch (err) {
    console.error('Invalid raw JSON:', err.message);
    process.exit(1);
  }
} else {
  printUsage(1);
}

const rawJson = JSON.stringify(payload);
if (Buffer.byteLength(rawJson, 'utf8') > CMD_MAX_BYTES) {
  console.error(`Command exceeds ${CMD_MAX_BYTES}-byte firmware limit (${Buffer.byteLength(rawJson, 'utf8')} bytes)`);
  process.exit(1);
}

console.log(`Connecting to ${new URL(MQTT_URL).host} (Device: ${DEVICE_ID})...`);
const client = mqtt.connect(MQTT_URL, {
  username: MQTT_USER,
  password: MQTT_PASSWORD,
  clientId: makeClientId('cli'),
  clean: true,
});

let specChunks = 0;
const acceptedIds = new Set(payload.id ? [payload.id] : []);
let retryTimer = null;

const timer = setTimeout(() => {
  if (retryTimer) clearTimeout(retryTimer);
  console.error('Timeout waiting for device reply (device may be offline or busy).');
  client.end(true);
  process.exit(1);
}, timeoutMs);

function finish() {
  clearTimeout(timer);
  if (retryTimer) clearTimeout(retryTimer);
  client.end();
  process.exit(0);
}

client.on('connect', () => {
  client.subscribe([T.event, T.health], { qos: 1 }, (err) => {
    if (err) {
      console.error('Subscribe failed:', err.message);
      finish();
      return;
    }
    setTimeout(() => {
      console.log(`Publishing -> ${T.command}`);
      if (payload.cmd === 'health' && payload.test === 'espreset') {
        client.publish(T.command, rawJson, { qos: 1, retain: false }, () => {
          console.log('ESP reset sent (device will drop and reconnect in ~10-15s).');
          finish();
        });
        return;
      }
      client.publish(T.command, rawJson, { qos: 1, retain: false });
      if (!multiPart && payload.id && sub !== 'scan' && !(sub === 'robot' && (payload.action === 'scan' || payload.action === 'span'))) {
        retryTimer = setTimeout(() => {
          const retryId = `${String(payload.id).slice(0, 26)}-r1`;
          const retryJson = JSON.stringify({ ...payload, id: retryId });
          if (Buffer.byteLength(retryJson, 'utf8') <= CMD_MAX_BYTES) {
            acceptedIds.add(retryId);
            client.publish(T.command, retryJson, { qos: 1, retain: false });
          }
        }, 4000);
      }
    }, 100);
  });
});

client.on('message', (topic, msg, pkt) => {
  if (pkt.retain) return;
  const text = msg.toString();
  let j = null;
  try { j = JSON.parse(text); } catch { return; }

  if (multiPart === 'wifiscan' && topic === T.event && j.wifiscan === 'aps' && (!j.id || acceptedIds.has(j.id))) {
    console.log(`[REPLY ${j.part}/${j.of}] ${text}`);
    if (j.part >= j.of) finish();
    return;
  }

  if (multiPart === 'scanreport' && topic === T.event) {
    if (j.scan === 'report' && (!j.id || acceptedIds.has(j.id))) {
      console.log(`[REPORT] ${text}`);
    } else if (j.scan === 'spec') {
      specChunks++;
      console.log(`[SPEC ${specChunks}/3] ${text}`);
      if (specChunks >= 3) finish();
    }
    return;
  }

  if (topic === replyTopic) {
    if ((j.id && acceptedIds.has(j.id)) || (payload.test === 'hang' && j.test === 'hang')) {
      console.log(`[REPLY ${topic}]: ${text}`);
      finish();
    }
  }
});

client.on('error', (err) => {
  console.error('MQTT error:', err.message);
});
