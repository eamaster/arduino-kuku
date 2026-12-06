#!/usr/bin/env node
'use strict';

// =====================================================================
// sensors.js -- Unified OpenClaw VPS MQTT CLI for KukuMega
// Single source of truth for: emotion, say, temp, light, buzz, alert,
// autosleep, ir, robot (on/off/auto/manual/status/speed/fwd/back/left/
// right/stop/scan/span), wifiscan, and 2.4 GHz scan.
// Reads broker credentials and DEVICE_ID from .env (zero hardcoding).
// =====================================================================

const mqtt = require('mqtt');
const path = require('path');
require('dotenv').config({ path: path.join(__dirname, '.env'), quiet: true });

const HOST = (process.env.MQTT_HOST || '127.0.0.1').trim();
const PORT = parseInt(process.env.MQTT_PORT || '1883', 10);
const USER = process.env.MQTT_USER || undefined;
const PASS = process.env.MQTT_PASSWORD || process.env.MQTT_PASS || undefined;
const DEVICE_ID = (process.env.DEVICE_ID || '').trim();
if (!DEVICE_ID || !USER || !PASS) {
  console.error('Configure DEVICE_ID, MQTT_USER and MQTT_PASSWORD in .env');
  process.exit(2);
}

const T_CMD = `kuku/${DEVICE_ID}/command`;
const T_EVT = `kuku/${DEVICE_ID}/event`;
const T_STATUS = `kuku/${DEVICE_ID}/status`;

const VALID_EMOTIONS = Object.freeze([
  'neutral', 'happy', 'sad', 'angry', 'surprised', 'thinking', 'sleeping', 'offline',
]);
const EMOTION_ALIASES = Object.freeze({
  joy: 'happy',
  love: 'happy',
  anger: 'angry',
  surprise: 'surprised',
  sleep: 'sleeping',
  idle: 'neutral',
  listen: 'neutral',
  blink: 'neutral',
  wonder: 'thinking',
  wondering: 'thinking',
  think: 'thinking',
  confused: 'thinking',
  error: 'offline',
});
const ROBOT_ACTIONS = Object.freeze(['fwd', 'back', 'left', 'right', 'stop', 'scan', 'span', 'center', 'front']);

function resolveEmotion(raw) {
  const k = String(raw || '').toLowerCase().trim();
  const mapped = EMOTION_ALIASES[k] || k;
  return VALID_EMOTIONS.includes(mapped) ? mapped : null;
}

const argv = process.argv.slice(2);
const isStrict = argv.includes('--strict');
const isNoWait = argv.includes('--nowait') || argv.includes('--no-wait') || argv.includes('--async');
const filteredArgv = argv.filter((arg) => !arg.startsWith('--'));
const mode = (filteredArgv[0] || '').toLowerCase().trim();
const a1 = filteredArgv[1];
const a2 = filteredArgv[2];
const id = `cli-${Date.now().toString(36)}-${process.pid}`;

let payload = null;
let waitMs = 10000;

if (mode === 'emotion') {
  const em = resolveEmotion(a1);
  if (!em) {
    console.error(`usage: kuku-emotion <${VALID_EMOTIONS.join('|')}> [ttl_seconds] [--strict|--nowait]`);
    process.exit(1);
  }
  payload = { v: 1, id, emotion: em };
  const ttl = a2 != null ? parseInt(a2, 10) : 0;
  if (ttl > 0) payload.ttl = ttl;
  waitMs = 3000;
} else if (mode === 'say') {
  if (!a1) {
    console.error('usage: kuku-say "<text>" [secs 2-120] [--strict|--nowait]');
    process.exit(1);
  }
  const cleanText = String(a1)
    .normalize('NFKD')
    .replace(/[^\x20-\x7e]/g, '')
    .replace(/["\\]/g, "'")
    .trim()
    .slice(0, 42);
  const secs = Math.max(2, Math.min(120, parseInt(a2 || '12', 10) || 12));
  payload = { v: 1, id, cmd: 'say', text: cleanText, secs };
  waitMs = 3000;
} else if (mode === 'temp') {
  payload = { v: 1, id, cmd: 'temp' };
} else if (mode === 'light') {
  payload = { v: 1, id, cmd: 'light' };
} else if (mode === 'buzz') {
  const freq = parseInt(a1 || '2000', 10);
  const ms = parseInt(a2 || '200', 10);
  if (!(freq >= 50 && freq <= 10000 && ms >= 10 && ms <= 3000)) {
    console.error('usage: kuku-buzz <freq 50-10000> <ms 10-3000> [--strict|--nowait]');
    process.exit(1);
  }
  payload = { v: 1, id, cmd: 'buzz', freq, ms };
  waitMs = 3000;
} else if (mode === 'scan') {
  if ((a1 || '').toLowerCase() === 'off') {
    payload = { v: 1, id, cmd: 'scan', on: false };
    waitMs = 15000;
  } else {
    const secs = parseInt(a1 || '20', 10);
    if (!(secs >= 5 && secs <= 600)) {
      console.error('usage: kuku-scan [secs 5-600] | off');
      process.exit(1);
    }
    payload = { v: 1, id, cmd: 'scan', on: true, secs };
    waitMs = secs * 1000 + 20000;
  }
} else if (mode === 'wifiscan') {
  payload = { v: 1, id, cmd: 'wifiscan' };
  waitMs = 18000;
} else if (mode === 'wifi') {
  if (!a1) {
    console.error('usage: kuku-wifi <ssid|reset> [password]');
    process.exit(1);
  }
  if (a1.toLowerCase() === 'reset') {
    payload = { v: 1, id, cmd: 'wifi', reset: true };
  } else {
    payload = { v: 1, id, cmd: 'wifi', ssid: String(a1).slice(0, 32), pass: a2 != null ? String(a2).slice(0, 64) : '' };
  }
  waitMs = 12000;
} else if (mode === 'autosleep') {
  const on = (a1 || '').toLowerCase();
  if (on !== 'on' && on !== 'off') {
    console.error('usage: kuku-autosleep on|off [pct 1-90]');
    process.exit(1);
  }
  payload = { v: 1, id, cmd: 'autosleep', on: on === 'on' };
  if (a2 !== undefined) {
    const p = parseInt(a2, 10);
    if (!(p >= 1 && p <= 90)) {
      console.error('pct must be 1-90');
      process.exit(1);
    }
    payload.pct = p;
  }
} else if (mode === 'alert') {
  const n = Number(a1);
  if (!Number.isFinite(n)) {
    console.error('usage: kuku-alert <tempC 0-100>');
    process.exit(1);
  }
  payload = { v: 1, id, cmd: 'alert', tempC: Math.max(0, Math.min(100, Math.round(n))) };
} else if (mode === 'ir') {
  const a = (a1 || 'status').toLowerCase();
  payload = { v: 1, id, cmd: 'ir' };
  if (a === 'on' || a === 'off') {
    payload.on = a === 'on';
  } else if (a === 'sens') {
    const n = parseInt(a2, 10);
    if (!(n >= 1 && n <= 6)) {
      console.error('sens must be 1-6 (1 = most sensitive)');
      process.exit(1);
    }
    payload.sens = n;
  } else if (a === 'react') {
    if (a2 !== 'on' && a2 !== 'off') {
      console.error('usage: kuku-ir react on|off');
      process.exit(1);
    }
    payload.react = a2 === 'on';
  } else if (a === 'test') {
    const m = (a2 || '').toLowerCase();
    if (!['carrier', 'led', 'stop'].includes(m)) {
      console.error('usage: kuku-ir test carrier|led|stop [secs 1-120]');
      process.exit(1);
    }
    payload.test = m;
    payload.secs = Math.max(1, Math.min(120, parseInt(argv[3] || '30', 10) || 30));
  } else if (a !== 'status') {
    console.error('usage: kuku-ir on|off|status|sens <1-6>|react on|off|notify on|off');
    process.exit(1);
  }
} else if (mode === 'robot') {
  const args = argv.slice(1);
  const a = (args[0] || 'status').toLowerCase();
  let speed;
  let ms;
  for (let i = 1; i < args.length; i++) {
    if (args[i] === 'speed' && args[i + 1] != null) speed = Number(args[++i]);
    else if (args[i] === 'ms' && args[i + 1] != null) ms = Number(args[++i]);
  }
  if (a === 'on' || a === 'auto') {
    payload = { v: 1, id, cmd: 'robot', on: true, mode: 'auto' };
  } else if (a === 'off') {
    payload = { v: 1, id, cmd: 'robot', on: false, mode: 'off' };
  } else if (a === 'manual') {
    payload = { v: 1, id, cmd: 'robot', mode: 'manual' };
  } else if (a === 'status') {
    payload = { v: 1, id, cmd: 'robot' };
  } else if (a === 'speed' && args[1] != null && !Number.isNaN(Number(args[1]))) {
    payload = { v: 1, id, cmd: 'robot', speed: Math.max(0, Math.min(255, Number(args[1]) | 0)) };
  } else if (ROBOT_ACTIONS.includes(a)) {
    payload = { v: 1, id, cmd: 'robot', action: a };
    if (!['scan', 'span', 'center', 'front'].includes(a)) {
      payload.mode = 'manual';
    }
    if (speed != null && !Number.isNaN(speed)) payload.speed = Math.max(0, Math.min(255, speed | 0));
    if (ms != null && !Number.isNaN(ms)) payload.ms = Math.max(0, Math.min(60000, ms | 0));
    if (a === 'scan' || a === 'span') waitMs = 15000;
  } else {
    console.error('usage: kuku-robot on|off|auto|manual|status|speed N|fwd|back|left|right|stop|scan|span [speed N] [ms N]');
    process.exit(1);
  }
} else {
  console.error('usage: sensors.js emotion|say|temp|light|buzz|alert|autosleep|ir|robot|wifiscan|wifi|scan ...');
  process.exit(1);
}

const c = mqtt.connect(process.env.MQTT_URL || `mqtt://${HOST}:${PORT}`, {
  username: USER,
  password: PASS,
  clientId: `kuku-cli-${process.pid}-${Date.now().toString(36)}`,
  clean: true,
});

const wifiAps = [];
let wifiHome = '';

const acceptedIds = new Set([id]);
let retryTimer = null;

const timer = setTimeout(() => {
  if (retryTimer) clearTimeout(retryTimer);
  if ((mode === 'buzz' || mode === 'emotion' || mode === 'say') && !isStrict) {
    console.log(`[WARN] Kuku did not ACK within ${waitMs}ms (device might be offline or asleep). Command sent (best-effort).`);
    c.end(true);
    process.exit(0);
  } else {
    console.log('Timeout waiting for ACK (device might be offline or busy).');
    c.end(true);
    process.exit(3);
  }
}, waitMs);

c.on('connect', () => {
  c.subscribe([T_EVT, T_STATUS], { qos: 0 }, (err) => {
    if (err) {
      console.error('Subscribe error:', err.message);
      clearTimeout(timer);
      c.end(true);
      process.exit(4);
    }
    setTimeout(() => {
      c.publish(T_CMD, JSON.stringify(payload), { qos: 0, retain: false });
      if (isNoWait) {
        console.log(`[NOWAIT] Command dispatched to ${T_CMD}`);
        clearTimeout(timer);
        c.end();
        process.exit(0);
      }
      if (mode !== 'scan' && mode !== 'wifiscan' && !(mode === 'robot' && (payload.action === 'scan' || payload.action === 'span'))) {
        retryTimer = setTimeout(() => {
          const retryId = `${id.slice(0, 26)}-r1`;
          acceptedIds.add(retryId);
          c.publish(T_CMD, JSON.stringify({ ...payload, id: retryId }), { qos: 0, retain: false });
        }, 1500);
      }
    }, 50);
  });
});

c.on('message', (_topic, m, pkt) => {
  if (_topic === T_STATUS) {
    try {
      const sj = JSON.parse(m.toString());
      if (sj.status === 'offline') {
        if ((mode === 'buzz' || mode === 'emotion' || mode === 'say') && !isStrict) {
          console.log(`[NOTICE] Kuku is currently offline (LWT). Command dispatched (best-effort).`);
          clearTimeout(timer);
          if (retryTimer) clearTimeout(retryTimer);
          c.end();
          process.exit(0);
        }
      }
    } catch {}
    return;
  }
  if (pkt && pkt.retain) return;
  let j;
  try {
    j = JSON.parse(m.toString());
  } catch {
    return;
  }

  if (mode === 'scan') {
    onScan(j, m);
    return;
  }

  if (mode === 'wifiscan' && j.wifiscan === 'aps' && (!j.id || acceptedIds.has(j.id))) {
    if (j.ok === false) {
      clearTimeout(timer);
      console.log(`Wi-Fi scan refused: ${m.toString()}`);
      c.end();
      process.exit(2);
    }
    if (j.home) wifiHome = j.home;
    if (Array.isArray(j.aps)) wifiAps.push(...j.aps);
    if (j.part >= j.of) {
      clearTimeout(timer);
      console.log(`Kuku Wi-Fi scan (${wifiAps.length} APs, home="${wifiHome || '?'}"):`);
      wifiAps.forEach((ap) => {
        console.log(`  ch ${ap[1]} (${ap[2]} dBm): ${ap[0] || '<hidden>'}`);
      });
      c.end();
      process.exit(0);
    }
    return;
  }

  if (!acceptedIds.has(j.id)) return;
  clearTimeout(timer);
  if (retryTimer) clearTimeout(retryTimer);

  if (mode === 'emotion') {
    console.log(`[ACK RECEIVED FROM KUKU]: ${m.toString()}`);
  } else if (mode === 'say') {
    if (!j.ok) {
      console.log(`Kuku refused (busy scanning?): ${m.toString()}`);
      c.end();
      process.exit(2);
    }
    console.log(`Kuku says "${payload.text}" for ${payload.secs}s`);
  } else if (mode === 'temp') {
    console.log(
      j.tempC != null
        ? `Kuku temperature: ${j.tempC} C${j.lightPct != null ? ` (light ${j.lightPct}%)` : ''}`
        : `ACK without tempC: ${m.toString()}`
    );
  } else if (mode === 'light') {
    console.log(`Kuku light: ${j.lightPct}% (raw ${j.lightRaw}/1023)`);
  } else if (mode === 'autosleep') {
    console.log(`Kuku auto-sleep ${j.on ? 'ON' : 'OFF'}, dark threshold ${j.pct}% (ack: ${m.toString()})`);
  } else if (mode === 'alert') {
    console.log(`Kuku temperature alert set to ${j.alertC} C (ack: ${m.toString()})`);
  } else if (mode === 'robot') {
    let line = `Kuku robot: ${j.on ? 'ON' : 'OFF'} mode=${j.mode || '?'} st=${j.st || '?'} cm=${j.cm != null ? j.cm : '?'}`;
    if (j.spd != null) line += ` spd=${j.spd}`;
    if (j.action) line += ` action=${j.action}`;
    if (j.l != null && j.c != null && j.r != null) {
      line += ` scan(L=${j.l}cm C=${j.c}cm R=${j.r}cm)`;
    }
    console.log(line);
  } else if (mode === 'ir') {
    const groundStr = j.near ? 'GROUND (reflection OK)' : 'CLIFF (no ground reflection)';
    console.log(
      `Kuku ground IR (D23): ${j.on ? 'ON' : 'OFF'}, state=${groundStr}, react=${j.react ? 'on' : 'off'}, strength=${j.str}/8, transitions=${j.cnt}`
    );
  } else {
    console.log(`[ACK RECEIVED FROM KUKU]: ${m.toString()}`);
  }

  c.end();
  process.exit(0);
});

c.on('error', (e) => {
  console.error('MQTT error:', e.message);
  process.exit(4);
});

function wifiOf(k) {
  const f = 2400 + k;
  const out = [];
  for (let n = 1; n <= 13; n++) {
    if (Math.abs(f - (2407 + 5 * n)) <= 11) out.push(n);
  }
  return out;
}

function onScan(j, m) {
  if (acceptedIds.has(j.id) && j.cmd === 'scan') {
    if (!j.ok) {
      console.log('Scan refused (NRF24 disabled or not detected):', m.toString());
      clearTimeout(timer);
      c.end();
      process.exit(5);
    }
    if (payload.on) {
      console.log(`Scanning 2.4 GHz for ${payload.secs}s (LCD shows the bar graph)...`);
    }
    return;
  }
  if (j.scan !== 'report') return;
  clearTimeout(timer);
  console.log(`2.4 GHz scan report: ${j.secs}s, ${j.sweeps} sweeps (hit% = sweeps with RPD > -64 dBm)`);
  (j.top || []).forEach(([k, p], i) => {
    console.log(`  #${i + 1} nRF ch ${k} = ${2400 + k} MHz: ${p}%  (inside Wi-Fi ch ${wifiOf(k).join('/')})`);
  });
  if (!(j.top || []).length) console.log('  (no activity detected)');
  console.log(`Busiest Wi-Fi channel (estimate): ${j.wifiBusiest || 'none'}${j.wifiBusiest ? ` (${2407 + 5 * j.wifiBusiest} MHz)` : ''}`);
  console.log(`Kuku's own AP channel: ${j.wifiHome || 'unknown'}`);
  c.end();
  process.exit(0);
}

