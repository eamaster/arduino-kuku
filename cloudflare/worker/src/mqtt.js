// =====================================================================
// cloudflare/worker/src/mqtt.js
// Ultra-lightweight, zero-dependency MQTT 3.1.1 publisher over WebSocket
// Runs natively on Cloudflare Workers edge runtime (V8 / WinterCG).
// =====================================================================

/**
 * Encodes an MQTT remaining length field (1-4 bytes).
 * @param {number} len
 * @returns {number[]}
 */
export function encodeRemainingLength(len) {
  const bytes = [];
  do {
    let digit = len % 128;
    len = Math.floor(len / 128);
    if (len > 0) digit |= 0x80;
    bytes.push(digit);
  } while (len > 0);
  return bytes;
}

/**
 * Builds an MQTT 3.1.1 CONNECT packet.
 * @param {string} clientId
 * @param {string} [username]
 * @param {string} [password]
 * @returns {Uint8Array}
 */
export function makeConnectPacket(clientId, username, password) {
  const enc = new TextEncoder();
  const idBytes = enc.encode(clientId);

  let flags = 0x02; // Clean session
  let userBytes = null;
  let passBytes = null;

  if (username) {
    flags |= 0x80;
    userBytes = enc.encode(username);
  }
  if (password) {
    flags |= 0x40;
    passBytes = enc.encode(password);
  }

  // Variable header: Protocol "MQTT", Level 4, Flags, KeepAlive (60s)
  const varHeader = [0x00, 0x04, 0x4d, 0x51, 0x54, 0x54, 0x04, flags, 0x00, 0x3c];

  // Payload: ClientId + [Username] + [Password]
  const payload = [idBytes.length >> 8, idBytes.length & 0xff, ...idBytes];
  if (userBytes) {
    payload.push(userBytes.length >> 8, userBytes.length & 0xff, ...userBytes);
  }
  if (passBytes) {
    payload.push(passBytes.length >> 8, passBytes.length & 0xff, ...passBytes);
  }

  const remLen = varHeader.length + payload.length;
  return new Uint8Array([0x10, ...encodeRemainingLength(remLen), ...varHeader, ...payload]);
}

/**
 * Builds an MQTT 3.1.1 PUBLISH packet (QoS 0).
 * @param {string} topic
 * @param {string} payloadStr
 * @returns {Uint8Array}
 */
function makePublishPacket(topic, payloadStr) {
  const enc = new TextEncoder();
  const topicBytes = enc.encode(topic);
  const msgBytes = enc.encode(payloadStr);

  const varHeader = [topicBytes.length >> 8, topicBytes.length & 0xff, ...topicBytes];
  const remLen = varHeader.length + msgBytes.length;
  return new Uint8Array([0x30, ...encodeRemainingLength(remLen), ...varHeader, ...msgBytes]);
}

/**
 * Connects to an MQTT WebSocket broker, sends CONNECT, waits for CONNACK,
 * transmits a PUBLISH packet, sends DISCONNECT, and gracefully closes.
 *
 * @param {string} brokerWssUrl - e.g. "wss://broker.emqx.io:8084/mqtt"
 * @param {string} topic - e.g. "kuku/mega1280/command"
 * @param {string|object} payload - JSON string or object
 * @param {object} [options]
 * @param {string} [options.clientId]
 * @param {string} [options.username]
 * @param {string} [options.password]
 * @param {number} [options.timeoutMs=5000]
 * @returns {Promise<{ ok: boolean, durationMs: number }>}
 */
export async function publishMqttWss(brokerWssUrl, topic, payload, options = {}) {
  const payloadStr = typeof payload === "string" ? payload : JSON.stringify(payload);
  const clientId = options.clientId || `cf-kuku-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 6)}`;
  const timeoutMs = options.timeoutMs || 8000;
  const startTime = Date.now();

  return new Promise((resolve, reject) => {
    let ws;
    let timer;

    const cleanup = () => {
      clearTimeout(timer);
      if (ws) {
        try {
          ws.close();
        } catch {}
      }
    };

    timer = setTimeout(() => {
      cleanup();
      reject(new Error(`MQTT publish timeout after ${timeoutMs}ms (broker: ${brokerWssUrl})`));
    }, timeoutMs);

    try {
      ws = new WebSocket(brokerWssUrl, "mqtt");
      ws.binaryType = "arraybuffer";

      ws.onopen = () => {
        const connectPkt = makeConnectPacket(clientId, options.username, options.password);
        ws.send(connectPkt);
      };

      ws.onmessage = (event) => {
        const u8 = new Uint8Array(event.data);
        const pktType = u8[0] & 0xf0;

        // 0x20 = CONNACK
        if (pktType === 0x20) {
          const returnCode = u8.length === 4 && u8[1] === 2 ? u8[3] : 255;
          if (returnCode !== 0) {
            cleanup();
            reject(new Error(`MQTT broker rejected connection: code 0x${returnCode.toString(16)}`));
            return;
          }

          // Send PUBLISH
          const pubPkt = makePublishPacket(topic, payloadStr);
          ws.send(pubPkt);

          // Graceful DISCONNECT
          try {
            ws.send(new Uint8Array([0xe0, 0x00]));
          } catch {}

          cleanup();
          resolve({ ok: true, durationMs: Date.now() - startTime });
        }
      };

      ws.onerror = (err) => {
        cleanup();
        reject(new Error(`WebSocket error connecting to ${brokerWssUrl}: ${err?.message || "connection failed"}`));
      };

      ws.onclose = () => {
        // Connection closed normally
      };
    } catch (err) {
      cleanup();
      reject(err);
    }
  });
}

