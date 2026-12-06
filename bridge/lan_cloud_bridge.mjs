/**
 * Optional directional broker-to-broker forwarder (`kuku/<DEVICE_ID>/#`)
 * between a local LAN broker (`MQTT_HOST:MQTT_PORT`) and an upstream cloud/VPS
 * broker (`MQTT_CLOUD_URL`).
 *
 * Loop prevention:
 *   1. Refuses to bridge identical broker endpoints (`host:port`).
 *   2. Uses strict directional topic routing (`telemetry/health/status/event` LAN -> Cloud,
 *      `command` Cloud -> LAN) so cross-broker echo loops cannot occur even if another
 *      bridge is active.
 *   3. Deduplicates identical `(direction, topic, payload)` packets for 60s.
 */
import mqtt from 'mqtt';
import cfg from './config.js';

const {
  DEVICE_ID,
  MQTT_URL: LAN_URL,
  MQTT_USER: LAN_USER,
  MQTT_PASSWORD: LAN_PASS,
  MQTT_CLOUD_URL: CLOUD_URL,
  MQTT_CLOUD_USER: CLOUD_USER,
  MQTT_CLOUD_PASSWORD: CLOUD_PASS,
  topics,
  makeClientId,
} = cfg;

if (!/^(mqtts|wss):\/\//.test(CLOUD_URL) || !CLOUD_USER || !CLOUD_PASS) {
  console.error('[LAN-CLOUD] Configure a TLS cloud broker URL and its credentials.');
  process.exit(1);
}

function endpointKey(rawUrl) {
  const u = new URL(rawUrl);
  const port = u.port || (u.protocol === 'mqtts:' || u.protocol === 'wss:' ? '8883' : '1883');
  return `${u.hostname.toLowerCase()}:${port}`;
}

if (endpointKey(LAN_URL) === endpointKey(CLOUD_URL)) {
  console.error(`[LAN-CLOUD] Refusing self-bridge on identical endpoint ${endpointKey(LAN_URL)}.`);
  process.exit(1);
}

const T = topics(DEVICE_ID);
const DEVICE_TOPICS = [T.status, T.telemetry, T.health, T.event];
const CONTROL_TOPICS = [T.command];
const DEDUPE_MS = 60000;
const recent = new Map();

function isDuplicate(dir, topic, payload) {
  const key = `${dir}|${topic}|${payload}`;
  const now = Date.now();
  const prev = recent.get(key);
  if (prev && now - prev < DEDUPE_MS) return true;
  recent.set(key, now);
  if (recent.size > 500) {
    recent.delete(recent.keys().next().value);
  }
  return false;
}

function forwardPacket(dir, allowedTopics, targetClient, targetOk, topic, payload, pkt) {
  if (!targetOk || payload.length > 65536 || pkt.retain || !allowedTopics.includes(topic)) return;
  const s = payload.toString();
  if (isDuplicate(dir, topic, s)) return;
  targetClient.publish(topic, payload, { retain: false, qos: 0 });
  console.log(`[LAN-CLOUD] ${dir} ${topic}`);
}

const lan = mqtt.connect(LAN_URL, {
  clientId: makeClientId('lan-fwd'),
  clean: true,
  reconnectPeriod: 3000,
  username: LAN_USER,
  password: LAN_PASS,
});

const cloud = mqtt.connect(CLOUD_URL, {
  clientId: makeClientId('cloud-fwd'),
  clean: true,
  reconnectPeriod: 3000,
  username: CLOUD_USER,
  password: CLOUD_PASS,
});

let lanOk = false;
let cloudOk = false;
let seeded = false;

function seedCloudFromLan() {
  if (seeded || !(lanOk && cloudOk)) return;
  seeded = true;
  const snap = mqtt.connect(LAN_URL, {
    clientId: makeClientId('lan-snap'),
    clean: true,
    username: LAN_USER,
    password: LAN_PASS,
  });
  const got = new Set();
  snap.on('connect', () => snap.subscribe(DEVICE_TOPICS));
  snap.on('message', (topic, payload, pkt) => {
    if (!pkt.retain || got.has(topic) || !DEVICE_TOPICS.includes(topic)) return;
    got.add(topic);
    const s = payload.toString();
    console.log(`[LAN-CLOUD] seed ${topic}`);
    isDuplicate('l2c', topic, s);
    cloud.publish(topic, payload, { retain: true, qos: 0 });
  });
  setTimeout(() => snap.end(true), 5000);
}

function subBoth() {
  if (!(lanOk && cloudOk)) return;
  lan.subscribe(DEVICE_TOPICS, (e) =>
    console.log(e ? `[LAN-CLOUD] lan sub err ${e.message}` : `[LAN-CLOUD] lan sub device topics (${DEVICE_TOPICS.length})`)
  );
  cloud.subscribe(CONTROL_TOPICS, (e) =>
    console.log(e ? `[LAN-CLOUD] cloud sub err ${e.message}` : `[LAN-CLOUD] cloud sub control topics (${CONTROL_TOPICS.length})`)
  );
  seedCloudFromLan();
}

lan.on('connect', () => { lanOk = true; console.log(`[LAN-CLOUD] lan connected ${new URL(LAN_URL).host}`); subBoth(); });
cloud.on('connect', () => { cloudOk = true; console.log(`[LAN-CLOUD] cloud connected ${new URL(CLOUD_URL).host}`); subBoth(); });
lan.on('offline', () => { lanOk = false; console.warn('[LAN-CLOUD] lan offline'); });
cloud.on('offline', () => { cloudOk = false; console.warn('[LAN-CLOUD] cloud offline'); });
lan.on('error', (e) => console.error('[LAN-CLOUD] lan err:', e.message));
cloud.on('error', (e) => console.error('[LAN-CLOUD] cloud err:', e.message));

lan.on('message', (topic, payload, pkt) => forwardPacket('->cloud', DEVICE_TOPICS, cloud, cloudOk, topic, payload, pkt));
cloud.on('message', (topic, payload, pkt) => forwardPacket('->lan', CONTROL_TOPICS, lan, lanOk, topic, payload, pkt));

console.log(`[LAN-CLOUD] DEVICE_ID=${DEVICE_ID}`);
console.log(`[LAN-CLOUD] bridging ${new URL(LAN_URL).host} (device->) <-> ${new URL(CLOUD_URL).host} (<-cmd)`);
