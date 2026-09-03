const mqtt = require('mqtt');
require('dotenv').config();

const MQTT_HOST = process.env.MQTT_HOST || 'broker.emqx.io';
const MQTT_PORT = parseInt(process.env.MQTT_PORT || '1883', 10);
const DEVICE_ID = process.env.DEVICE_ID || 'mega1280-kuku-01';

const TOPIC_CMD = `kuku/${DEVICE_ID}/command`;
const TOPIC_EVENT = `kuku/${DEVICE_ID}/event`;
const TOPIC_STATUS = `kuku/${DEVICE_ID}/status`;

const emotion = process.argv[2] || 'happy';
const ttl = process.argv[3] ? parseInt(process.argv[3], 10) : 0;

console.log(`Connecting to mqtt://${MQTT_HOST}:${MQTT_PORT}...`);
const client = mqtt.connect(`mqtt://${MQTT_HOST}:${MQTT_PORT}`, {
  clientId: `test_sender_${Date.now()}`
});

client.on('connect', () => {
  console.log('Connected to broker!');
  
  // Listen for device event ACK
  client.subscribe(TOPIC_EVENT, (err) => {
    if (!err) console.log(`Subscribed to ACK topic: ${TOPIC_EVENT}`);
  });

  const payload = {
    v: 1,
    id: `test-${Date.now()}`,
    emotion: emotion
  };
  if (ttl > 0) payload.ttl = ttl;

  const msg = JSON.stringify(payload);
  console.log(`Publishing command to ${TOPIC_CMD}: ${msg}`);
  
  client.publish(TOPIC_CMD, msg, { qos: 0 }, (err) => {
    if (err) {
      console.error('Publish error:', err);
    } else {
      console.log('Command sent successfully!');
      console.log('Waiting 5 seconds for device ACK...');
    }
  });
});

client.on('message', (topic, message) => {
  console.log(`\n>>> Received from ${topic}: ${message.toString()}`);
  console.log('Device successfully processed the emotion command!');
  client.end();
  process.exit(0);
});

setTimeout(() => {
  console.log('Closing test script.');
  client.end();
  process.exit(0);
}, 6000);
