import { makeConnectPacket, encodeRemainingLength } from "./mqtt.js";

// MQTT packet boundaries need not match WebSocket message boundaries.
export function decoder(topic, receive) {
  let pending = new Uint8Array();
  const text = new TextDecoder("utf-8", { fatal: true });
  return chunk => {
    if (chunk.byteLength > 4096) throw Error("Oversized frame");
    pending = new Uint8Array([...pending, ...new Uint8Array(chunk)]);
    while (pending.length >= 2) {
      let i = 1, size = 0, digit;
      do {
        if (i > 2) throw Error("Invalid length");
        if (i === pending.length) return;
        digit = pending[i++];
        size += (digit & 127) * (i === 2 ? 1 : 128);
      } while (digit & 128);
      if (size > 1024) throw Error("Oversized packet");
      if (pending.length < i + size) return;
      const type = pending[0];
      const body = pending.slice(i, i + size);
      pending = pending.slice(i + size);
      if (type === 0x30) { // only live, non-retained QoS 0
        const end = 2 + body[0] * 256 + body[1];
        if (end >= size || text.decode(body.slice(2, end)) !== topic) throw Error("Unexpected topic");
        receive(type, JSON.parse(text.decode(body.slice(end))));
      } else if (type === 0x20 || type === 0x90) receive(type, body);
    }
  };
}

export function readPair(url, topic, auth) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url, "mqtt");
    ws.binaryType = "arraybuffer";
    const samples = [];
    let subscribed = false;
    const finish = error => {
      clearTimeout(timer);
      ws.onclose = ws.onerror = ws.onmessage = ws.onopen = null;
      try { ws.close(); } catch {}
      if (error) reject(error);
      else resolve(samples);
    };
    const timer = setTimeout(() => finish(), 14000);
    const fail = () => finish(Error("Telemetry session failed"));
    ws.onclose = ws.onerror = fail;
    ws.onopen = () => ws.send(makeConnectPacket("ai-" + crypto.randomUUID().slice(0, 16), auth.username, auth.password));
    const parse = decoder(topic, (type, body) => {
      if (type === 0x20) {
        if (body.length !== 2 || body[1]) return fail();
        const bytes = new TextEncoder().encode(topic);
        ws.send(new Uint8Array([0x82, ...encodeRemainingLength(bytes.length + 5),
          0, 1, bytes.length >> 8, bytes.length & 255, ...bytes, 0]));
      } else if (type === 0x90) {
        if (body.length !== 3 || body[0] || body[1] !== 1 || body[2]) return fail();
        subscribed = true;
      } else if (subscribed && samples.length < 2) {
        samples.push(body);
        if (samples.length === 2) finish();
      }
    });
    ws.onmessage = e => { try { parse(e.data); } catch { fail(); } };
  });
}
