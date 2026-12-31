'use strict';

const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const dotenv = require('dotenv');

dotenv.config({ path: path.join(__dirname, '.env'), quiet: true });

// Optional OpenClaw local cloud-forwarder override file (if present on host)
const localAppData = process.env.LOCALAPPDATA || path.join(os.homedir(), 'AppData', 'Local');
const cloudEnvPath = path.join(localAppData, 'openclaw', 'kuku-mqtt-cloud.env');
if (fs.existsSync(cloudEnvPath)) {
  dotenv.config({ path: cloudEnvPath, override: false, quiet: true });
}

const MQTT_HOST = (process.env.MQTT_HOST || '127.0.0.1').trim();
const MQTT_PORT = parseInt(process.env.MQTT_PORT || '1883', 10);
const MQTT_URL = (process.env.MQTT_URL || `mqtt://${MQTT_HOST}:${MQTT_PORT}`).trim();
const MQTT_USER = process.env.MQTT_USER ? process.env.MQTT_USER.trim() : undefined;
const MQTT_PASSWORD = process.env.MQTT_PASSWORD || undefined;
if (!MQTT_USER || !MQTT_PASSWORD) throw new Error('Configure MQTT_USER and MQTT_PASSWORD in the bridge environment.');
const MQTT_BIND = (process.env.MQTT_BIND || '127.0.0.1').trim();

const MQTT_CLOUD_URL = (process.env.MQTT_CLOUD_URL || '').trim();
const MQTT_CLOUD_USER = process.env.MQTT_CLOUD_USER ? process.env.MQTT_CLOUD_USER.trim() : undefined;
const MQTT_CLOUD_PASSWORD = process.env.MQTT_CLOUD_PASSWORD || undefined;

const DEVICE_ID = (process.env.DEVICE_ID || 'mega1280-kuku-01').trim();
const TOPIC_PREFIX = 'kuku';
const CMD_VERSION = 1;
const CMD_MAX_BYTES = 224;

const VALID_EMOTIONS = Object.freeze([
  'neutral',
  'happy',
  'sad',
  'angry',
  'surprised',
  'thinking',
  'sleeping',
  'offline',
]);

const EMOTION_ALIASES = Object.freeze({
  joy: 'happy',
  love: 'happy',
  anger: 'angry',
  surprise: 'surprised',
  sleep: 'sleeping',
  idle: 'neutral',
  listen: 'neutral',
  wonder: 'thinking',
  wondering: 'thinking',
  think: 'thinking',
  confused: 'thinking',
  error: 'offline',
});

const ROBOT_ACTIONS = Object.freeze([
  'fwd',
  'back',
  'left',
  'right',
  'stop',
  'scan',
  'span',
  'center',
  'front',
]);

function topics(deviceId = DEVICE_ID) {
  const base = `${TOPIC_PREFIX}/${deviceId}`;
  return {
    base,
    all: `${base}/#`,
    command: `${base}/command`,
    status: `${base}/status`,
    event: `${base}/event`,
    telemetry: `${base}/telemetry`,
    health: `${base}/health`,
  };
}

function makeClientId(role = 'cli') {
  return `kuku-${role}-${process.pid}-${Date.now().toString(36)}`;
}

module.exports = {
  MQTT_HOST,
  MQTT_PORT,
  MQTT_URL,
  MQTT_USER,
  MQTT_PASSWORD,
  MQTT_BIND,
  MQTT_CLOUD_URL,
  MQTT_CLOUD_USER,
  MQTT_CLOUD_PASSWORD,
  DEVICE_ID,
  TOPIC_PREFIX,
  CMD_VERSION,
  CMD_MAX_BYTES,
  VALID_EMOTIONS,
  EMOTION_ALIASES,
  ROBOT_ACTIONS,
  topics,
  makeClientId,
};
