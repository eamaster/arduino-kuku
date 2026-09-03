const mqtt = require('mqtt');
const path = require('path');
require('dotenv').config({ path: path.join(__dirname, '.env') });

const MQTT_HOST = process.env.MQTT_HOST || 'broker.emqx.io';
const MQTT_PORT = process.env.MQTT_PORT || 1883;
const MQTT_USER = process.env.MQTT_USER || undefined;
const MQTT_PASSWORD = process.env.MQTT_PASSWORD || undefined;
const DEVICE_ID = process.env.DEVICE_ID || 'mega1280-kuku-01';

const TOPIC_CMD = `kuku/${DEVICE_ID}/command`;
const TOPIC_EVENT = `kuku/${DEVICE_ID}/event`;
const TOPIC_STATUS = `kuku/${DEVICE_ID}/status`;

const VALID_EMOTIONS = ['neutral', 'happy', 'sad', 'angry', 'surprised', 'thinking', 'sleeping', 'offline'];

const emotion = process.argv[2] ? process.argv[2].toLowerCase().trim() : null;

if (!emotion || !VALID_EMOTIONS.includes(emotion)) {
  console.log(`\nUsage: node send.js <emotion> [ttl_seconds]`);
  console.log(`Valid emotions: ${VALID_EMOTIONS.join(', ')}`);
  process.exit(1);
}

const ttl = process.argv[3] ? parseInt(process.argv[3], 10) : 0;
const connectUrl = `mqtt://${MQTT_HOST}:${MQTT_PORT}`;

console.log(`Connecting to ${connectUrl} (Device: ${DEVICE_ID})...`);

const client = mqtt.connect(connectUrl, {
  username: MQTT_USER,
  password: MQTT_PASSWORD,
  clientId: `kuku-cli-${Date.now()}`
});

client.on('connect', () => {
  console.log('Connected to broker!');
  client.subscribe(TOPIC_EVENT);

  const payload = {
    v: 1,
    id: `cli-${Date.now()}`,
    emotion: emotion
  };
  if (ttl > 0) payload.ttl = ttl;

  console.log(`Sending emotion: "${emotion}" to ${TOPIC_CMD}...`);
  client.publish(TOPIC_CMD, JSON.stringify(payload), () => {
    console.log('Sent! Waiting for device ACK...');
  });
});

client.on('message', (topic, msg) => {
  if (topic === TOPIC_EVENT) {
    console.log(`\n[ACK RECEIVED FROM KUKU]:`, msg.toString());
    client.end();
    process.exit(0);
  }
});

setTimeout(() => {
  console.log('Timeout waiting for ACK (device might be offline or busy).');
  client.end();
  process.exit(0);
}, 5000);
