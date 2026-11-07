/**
 * Optional bidirectional broker-to-broker forwarder (`kuku/<DEVICE_ID>/#`)
 * between a local LAN broker (`MQTT_HOST:MQTT_PORT`) and an upstream cloud/VPS
 * broker (`MQTT_CLOUD_URL`).
 *
 * Loop prevention: tracks `(direction, topic, payload)` for 15 seconds so
 * forwarded packets are never echoed back across the bridge.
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

if (!CLOUD_URL) {
  console.error('[LAN-CLOUD] Missing MQTT_CLOUD_URL in bridge/.env (e.g. mqtt://broker.example.com:1883).');
  process.exit(1);
}

const T = topics(DEVICE_ID);
const PREFIX = `${T.base}/`;
const DEDUPE_MS = 15000;
const recent = new Map();

function remember(dir, topic, payload) {
  const key = `${dir}|${topic}|${payload}`;
  recent.set(key, Date.now());
  if (recent.size > 500) {
    const now = Date.now();
    for (const [k, ts] of recent) {
      if (now - ts > DEDUPE_MS) recent.delete(k);
    }
  }
}

function seen(dir, topic, payload) {
  const ts = recent.get(`${dir}|${topic}|${payload}`);
  return Boolean(ts && Date.now() - ts < DEDUPE_MS);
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
  snap.on('connect', () => snap.subscribe(T.all));
  snap.on('message', (topic, payload, pkt) => {
    if (!pkt.retain || got.has(topic)) return;
    got.add(topic);
    const s = payload.toString();
    console.log(`[LAN-CLOUD] seed ${topic} ${s.slice(0, 80)}`);
    remember('l2c', topic, s);
    cloud.publish(topic, payload, { retain: true, qos: 0 });
    cloud.publish(topic, payload, { retain: false, qos: 0 });
  });
  setTimeout(() => snap.end(true), 5000);
}

function subBoth() {
  if (!(lanOk && cloudOk)) return;
  lan.subscribe(T.all, (e) =>
    console.log(e ? `[LAN-CLOUD] lan sub err ${e.message}` : `[LAN-CLOUD] lan sub ${T.all}`)
  );
  cloud.subscribe(T.all, (e) =>
    console.log(e ? `[LAN-CLOUD] cloud sub err ${e.message}` : `[LAN-CLOUD] cloud sub ${T.all}`)
  );
  seedCloudFromLan();
}

lan.on('connect', () => { lanOk = true; console.log(`[LAN-CLOUD] lan connected ${LAN_URL}`); subBoth(); });
cloud.on('connect', () => { cloudOk = true; console.log(`[LAN-CLOUD] cloud connected ${CLOUD_URL}`); subBoth(); });
lan.on('offline', () => { lanOk = false; console.warn('[LAN-CLOUD] lan offline'); });
cloud.on('offline', () => { cloudOk = false; console.warn('[LAN-CLOUD] cloud offline'); });
lan.on('error', (e) => console.error('[LAN-CLOUD] lan err:', e.message));
cloud.on('error', (e) => console.error('[LAN-CLOUD] cloud err:', e.message));

lan.on('message', (topic, payload, pkt) => {
  if (!topic.startsWith(PREFIX) || !cloudOk) return;
  const s = payload.toString();
  if (seen('c2l', topic, s)) return;
  remember('l2c', topic, s);
  cloud.publish(topic, payload, { retain: Boolean(pkt.retain), qos: 0 });
  if (pkt.retain) cloud.publish(topic, payload, { retain: false, qos: 0 });
  console.log(`[LAN-CLOUD] ->cloud ${topic} ${s.slice(0, 60)} retain=${Boolean(pkt.retain)}`);
});

cloud.on('message', (topic, payload, pkt) => {
  if (!topic.startsWith(PREFIX) || !lanOk) return;
  const s = payload.toString();
  if (seen('l2c', topic, s)) return;
  remember('c2l', topic, s);
  lan.publish(topic, payload, { retain: Boolean(pkt.retain), qos: 0 });
  console.log(`[LAN-CLOUD] ->lan ${topic} ${s.slice(0, 60)} retain=${Boolean(pkt.retain)}`);
});

console.log(`[LAN-CLOUD] DEVICE_ID=${DEVICE_ID}`);
console.log(`[LAN-CLOUD] bridging ${LAN_URL} <-> ${CLOUD_URL} topic ${T.all}`);
