/**
 * Optional local LAN MQTT broker (Aedes) for offline/LAN-only operation.
 * Binds to MQTT_BIND:MQTT_PORT from bridge/.env (defaults to 127.0.0.1:1883).
 * Raises maxClientsIdLength to 64 so `kuku-mcu-<DEVICE_ID>` (>23 chars) is accepted.
 */
import { createServer } from 'node:net';
import { Aedes } from 'aedes';
import cfg from './config.js';

const HOST = cfg.MQTT_BIND;
const PORT = cfg.MQTT_PORT;

const aedes = await Aedes.createBroker({ maxClientsIdLength: 64 });
aedes.authenticate = (_client, username, password, done) =>
  done(null, username === cfg.MQTT_USER && password?.toString() === cfg.MQTT_PASSWORD);
const server = createServer(aedes.handle);

server.listen(PORT, HOST, () => {
  console.log(`[LOCAL-MQTT] listening on ${HOST}:${PORT}`);
});

server.on('error', (err) => {
  console.error('[LOCAL-MQTT] server error:', err.message);
  process.exit(1);
});

aedes.on('client', (c) => console.log('[LOCAL-MQTT] client connect:', c.id));
aedes.on('clientDisconnect', (c) => console.log('[LOCAL-MQTT] client disconnect:', c && c.id));
aedes.on('clientError', (c, err) => console.warn('[LOCAL-MQTT] clientError:', c && c.id, err && err.message));
aedes.on('connectionError', (c, err) => console.warn('[LOCAL-MQTT] connectionError:', c && c.id, err && err.message));
aedes.on('publish', (packet, client) => {
  if (client && packet.topic && !String(packet.topic).startsWith('$')) {
    console.log('[LOCAL-MQTT] pub', client.id, packet.topic);
  }
});
