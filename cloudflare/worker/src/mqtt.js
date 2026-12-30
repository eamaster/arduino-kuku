// =====================================================================
// cloudflare/worker/src/mqtt.js
// Zero-dependency MQTT 3.1.1 publisher & snapshot client over WebSocket
// Runs natively on Cloudflare Workers edge runtime (V8 / WinterCG) & Node.
// =====================================================================

const TEXT_ENC = new TextEncoder();
const TEXT_DEC = new TextDecoder();

/**
 * Encodes an MQTT remaining length field (1-4 bytes).
 * @param {number} len
 * @returns {number[]}
 */
function encodeRemainingLength(len) {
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
 * Decodes an MQTT remaining length field starting at offset.
 * @param {Uint8Array} buf
 * @param {number} offset
 * @returns {{ value: number, bytes: number } | null}
 */
export function decodeRemainingLength(buf, offset) {
  let multiplier = 1;
  let value = 0;
  let bytes = 0;
  while (true) {
    if (offset + bytes >= buf.length) return null;
    const encoded = buf[offset + bytes];
    bytes++;
    value += (encoded & 0x7f) * multiplier;
    if ((encoded & 0x80) === 0) {
      return { value, bytes };
    }
    multiplier *= 128;
    if (bytes > 4) throw new Error("Malformed MQTT remaining length");
  }
}

/**
 * Appends two Uint8Arrays into a single buffer.
 * @param {Uint8Array} a
 * @param {Uint8Array} b
 * @returns {Uint8Array}
 */
function concatBytes(a, b) {
  if (!a || a.length === 0) return b;
  if (!b || b.length === 0) return a;
  const out = new Uint8Array(a.length + b.length);
  out.set(a, 0);
  out.set(b, a.length);
  return out;
}

/**
 * Parses zero or more complete MQTT packets from a byte stream buffer.
 * @param {Uint8Array} streamBuf
 * @returns {{ packets: Array<{ type: number, flags: number, body: Uint8Array }>, rest: Uint8Array }}
 */
export function parseMqttPackets(streamBuf) {
  const packets = [];
  let offset = 0;
  while (offset + 2 <= streamBuf.length) {
    const fixed = streamBuf[offset];
    const rem = decodeRemainingLength(streamBuf, offset + 1);
    if (!rem) break;
    const totalLen = 1 + rem.bytes + rem.value;
    if (offset + totalLen > streamBuf.length) break;
    packets.push({
      type: fixed & 0xf0,
      flags: fixed & 0x0f,
      body: streamBuf.subarray(offset + 1 + rem.bytes, offset + totalLen)
    });
    offset += totalLen;
  }
  return { packets, rest: streamBuf.subarray(offset) };
}

/**
 * Decodes an MQTT PUBLISH packet body into { topic, payloadStr }.
 * @param {Uint8Array} body
 * @param {number} flags
 * @returns {{ topic: string, payloadStr: string } | null}
 */
function decodePublishBody(body, flags) {
  if (body.length < 2) return null;
  const topicLen = (body[0] << 8) | body[1];
  let idx = 2 + topicLen;
  if (idx > body.length) return null;
  const topic = TEXT_DEC.decode(body.subarray(2, idx));
  const qos = (flags >> 1) & 0x03;
  if (qos > 0) idx += 2; // skip packet identifier
  const payloadStr = idx <= body.length ? TEXT_DEC.decode(body.subarray(idx)) : "";
  return { topic, payloadStr };
}

function makeClientId(prefix = "cf-kuku") {
  const rand = typeof crypto !== "undefined" && crypto.randomUUID
    ? crypto.randomUUID().slice(0, 8)
    : Math.random().toString(36).slice(2, 10);
  return `${prefix}-${Date.now().toString(36)}-${rand}`;
}

/**
 * Builds an MQTT 3.1.1 CONNECT packet.
 */
function makeConnectPacket(clientId, username, password) {
  const idBytes = TEXT_ENC.encode(clientId);

  let flags = 0x02; // Clean session
  let userBytes = null;
  let passBytes = null;

  if (username) {
    flags |= 0x80;
    userBytes = TEXT_ENC.encode(username);
  }
  if (password) {
    flags |= 0x40;
    passBytes = TEXT_ENC.encode(password);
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
 * Builds an MQTT 3.1.1 SUBSCRIBE packet (QoS 0).
 * @param {number} packetId
 * @param {string[]} topicFilters
 */
function makeSubscribePacket(packetId, topicFilters) {
  const payload = [packetId >> 8, packetId & 0xff];
  for (const filter of topicFilters) {
    const fBytes = TEXT_ENC.encode(filter);
    payload.push(fBytes.length >> 8, fBytes.length & 0xff, ...fBytes, 0x00);
  }
  return new Uint8Array([0x82, ...encodeRemainingLength(payload.length), ...payload]);
}

/**
 * Builds an MQTT 3.1.1 PUBLISH packet (QoS 0).
 */
function makePublishPacket(topic, payloadStr) {
  const topicBytes = TEXT_ENC.encode(topic);
  const msgBytes = TEXT_ENC.encode(payloadStr);

  const varHeader = [topicBytes.length >> 8, topicBytes.length & 0xff, ...topicBytes];
  const remLen = varHeader.length + msgBytes.length;
  return new Uint8Array([0x30, ...encodeRemainingLength(remLen), ...varHeader, ...msgBytes]);
}

function sleep(ms) {
  return new Promise((r) => setTimeout(r, ms));
}

function normalizeWsData(data) {
  if (data instanceof ArrayBuffer) return new Uint8Array(data);
  if (ArrayBuffer.isView(data)) return new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
  return new Uint8Array(0);
}

/**
 * Connects once over WebSocket MQTT 3.1.1 and publishes 1..N payloads
 * with optional spacing so ESP-01 Serial2 never suffers back-to-back UART collision.
 *
 * @param {string} brokerWssUrl
 * @param {string} topic
 * @param {Array<string|object>|string|object} payloads
 * @param {object} [options]
 * @returns {Promise<{ ok: boolean, count: number, durationMs: number }>}
 */
export async function publishMqttBatchWss(brokerWssUrl, topic, payloads, options = {}) {
  const list = Array.isArray(payloads) ? payloads : [payloads];
  if (list.length === 0) {
    return { ok: true, count: 0, durationMs: 0 };
  }
  const encodedPayloads = list.map((p) => (typeof p === "string" ? p : JSON.stringify(p)));
  const clientId = options.clientId || makeClientId("cf-pub");
  const gapMs = options.gapMs ?? 150;
  const timeoutMs = options.timeoutMs || 8000;
  const startTime = Date.now();

  return new Promise((resolve, reject) => {
    let ws;
    let timer;
    let rxBuf = new Uint8Array(0);
    let settled = false;

    const cleanup = () => {
      clearTimeout(timer);
      if (ws) {
        try { ws.close(); } catch {}
      }
    };

    const fail = (err) => {
      if (settled) return;
      settled = true;
      cleanup();
      reject(err);
    };

    const succeed = (count) => {
      if (settled) return;
      settled = true;
      try { ws.send(new Uint8Array([0xe0, 0x00])); } catch {}
      cleanup();
      resolve({ ok: true, count, durationMs: Date.now() - startTime });
    };

    timer = setTimeout(() => {
      fail(new Error(`MQTT publish timeout after ${timeoutMs}ms (broker: ${brokerWssUrl})`));
    }, timeoutMs);

    try {
      ws = new WebSocket(brokerWssUrl, "mqtt");
      ws.binaryType = "arraybuffer";

      ws.onopen = () => {
        ws.send(makeConnectPacket(clientId, options.username, options.password));
      };

      ws.onmessage = async (event) => {
        try {
          rxBuf = concatBytes(rxBuf, normalizeWsData(event.data));
          const { packets, rest } = parseMqttPackets(rxBuf);
          rxBuf = rest;

          for (const pkt of packets) {
            if (pkt.type === 0x20) { // CONNACK
              const rc = pkt.body.length >= 2 ? pkt.body[1] : 0;
              if (rc !== 0) {
                fail(new Error(`MQTT broker rejected connection: code 0x${rc.toString(16)}`));
                return;
              }
              for (let i = 0; i < encodedPayloads.length; i++) {
                if (settled) return;
                ws.send(makePublishPacket(topic, encodedPayloads[i]));
                if (i < encodedPayloads.length - 1 && gapMs > 0) {
                  await sleep(gapMs);
                }
              }
              succeed(encodedPayloads.length);
              return;
            }
          }
        } catch (err) {
          fail(err);
        }
      };

      ws.onerror = (err) => {
        fail(new Error(`WebSocket error connecting to ${brokerWssUrl}: ${err?.message || "connection failed"}`));
      };

      ws.onclose = () => {
        if (!settled) {
          fail(new Error(`MQTT WebSocket closed before publish completed`));
        }
      };
    } catch (err) {
      fail(err);
    }
  });
}

/**
 * Single-message MQTT 3.1.1 WebSocket publisher (wraps publishMqttBatchWss).
 */
export async function publishMqttWss(brokerWssUrl, topic, payload, options = {}) {
  return publishMqttBatchWss(brokerWssUrl, topic, [payload], { ...options, gapMs: 0 });
}

/**
 * Connects over WebSocket MQTT 3.1.1, subscribes to `${topicPrefix}/${deviceId}/+`,
 * optionally sends a command (e.g. live status query), and collects retained + live
 * messages for up to `waitMs`, resolving early once ACK + telemetry arrive.
 *
 * @param {string} brokerWssUrl
 * @param {string} topicPrefix
 * @param {string} deviceId
 * @param {object} [options]
 * @returns {Promise<{ ok: boolean, online: boolean, status: object|null, telemetry: object|null, health: object|null, ack: object|null, events: Array<object>, durationMs: number }>}
 */
export async function queryMqttSnapshot(brokerWssUrl, topicPrefix, deviceId, options = {}) {
  const clientId = options.clientId || makeClientId("cf-snap");
  const waitMs = Math.max(400, Math.min(5000, options.waitMs || 1800));
  const connectTimeoutMs = options.connectTimeoutMs || 6000;
  const subTopic = `${topicPrefix}/${deviceId}/+`;
  const cmdTopic = `${topicPrefix}/${deviceId}/command`;
  const cmdPayload = options.commandPayload || null;
  const reqId = cmdPayload && typeof cmdPayload === "object" ? cmdPayload.id : null;
  const startTime = Date.now();

  return new Promise((resolve, reject) => {
    let ws;
    let connectTimer;
    let collectTimer;
    let rxBuf = new Uint8Array(0);
    let settled = false;
    let commandSent = false;

    const state = {
      status: null,
      telemetry: null,
      health: null,
      ack: null,
      events: []
    };

    const cleanup = () => {
      clearTimeout(connectTimer);
      clearTimeout(collectTimer);
      if (ws) {
        try { ws.close(); } catch {}
      }
    };

    const finish = () => {
      if (settled) return;
      settled = true;
      try { ws?.send(new Uint8Array([0xe0, 0x00])); } catch {}
      cleanup();
      const online = state.status
        ? state.status.status === "online"
        : Boolean(state.telemetry || state.ack || state.health);
      resolve({
        ok: true,
        online,
        status: state.status,
        telemetry: state.telemetry,
        health: state.health,
        ack: state.ack,
        events: state.events.slice(-20),
        durationMs: Date.now() - startTime
      });
    };

    const fail = (err) => {
      if (settled) return;
      settled = true;
      cleanup();
      reject(err);
    };

    connectTimer = setTimeout(() => {
      fail(new Error(`MQTT snapshot connect timeout after ${connectTimeoutMs}ms`));
    }, connectTimeoutMs);

    try {
      ws = new WebSocket(brokerWssUrl, "mqtt");
      ws.binaryType = "arraybuffer";

      ws.onopen = () => {
        ws.send(makeConnectPacket(clientId, options.username, options.password));
      };

      ws.onmessage = (event) => {
        try {
          rxBuf = concatBytes(rxBuf, normalizeWsData(event.data));
          const { packets, rest } = parseMqttPackets(rxBuf);
          rxBuf = rest;

          for (const pkt of packets) {
            if (pkt.type === 0x20) { // CONNACK
              clearTimeout(connectTimer);
              const rc = pkt.body.length >= 2 ? pkt.body[1] : 0;
              if (rc !== 0) {
                fail(new Error(`MQTT broker rejected snapshot connection: code 0x${rc.toString(16)}`));
                return;
              }
              ws.send(makeSubscribePacket(1, [subTopic]));
              collectTimer = setTimeout(finish, waitMs);
            } else if (pkt.type === 0x90) { // SUBACK
              if (cmdPayload && !commandSent) {
                commandSent = true;
                const payloadStr = typeof cmdPayload === "string" ? cmdPayload : JSON.stringify(cmdPayload);
                // Small delay lets retained broker messages land before our live status ping
                setTimeout(() => {
                  if (!settled && ws.readyState === 1) {
                    ws.send(makePublishPacket(cmdTopic, payloadStr));
                  }
                }, 120);
              }
            } else if (pkt.type === 0x30) { // PUBLISH
              const decoded = decodePublishBody(pkt.body, pkt.flags);
              if (!decoded) continue;
              const channel = decoded.topic.split("/").pop();
              if (channel === "command") continue;
              let data;
              try {
                data = JSON.parse(decoded.payloadStr);
              } catch {
                continue;
              }
              const ts = new Date().toISOString();
              if (channel === "status") {
                state.status = data;
              } else if (channel === "telemetry") {
                state.telemetry = data;
              } else if (channel === "health") {
                state.health = data;
              } else if (channel === "event") {
                state.events.push({ ts, topic: channel, data });
                if ((reqId && data.id === reqId) || data.status === true) {
                  state.ack = data;
                }
              }
              if (channel !== "event") {
                state.events.push({ ts, topic: channel, data });
              }

              // Early exit once requested status ACK + telemetry both arrived
              if (cmdPayload && state.ack && state.telemetry) {
                setTimeout(finish, 80);
                return;
              }
              // Early exit if no command was sent and we received retained status + telemetry + health
              if (!cmdPayload && state.status && state.telemetry && state.health) {
                setTimeout(finish, 120);
                return;
              }
            }
          }
        } catch (err) {
          fail(err);
        }
      };

      ws.onerror = () => {
        fail(new Error(`MQTT WebSocket error connecting to ${brokerWssUrl}`));
      };

      ws.onclose = () => {
        if (!settled) {
          if (state.status || state.telemetry || state.health || state.ack) finish();
          else fail(new Error("MQTT WebSocket closed before snapshot received"));
        }
      };
    } catch (err) {
      fail(err);
    }
  });
}
