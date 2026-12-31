import { publishMqttWss } from "./mqtt.js";
import { readPair } from "./telemetry.js";

const emotions = ["happy", "thinking", "surprised", "sad"];
const schema = {
  type: "object", additionalProperties: false, required: ["emotion", "cautious"],
  properties: { emotion: { type: "string", enum: emotions }, cautious: { type: "boolean" } }
};

export function snapshot(j, device) {
  if (j?.id !== device || j.v !== 1 || j.mode !== "auto" || j.st !== "D" ||
      j.hole !== 0 || j.ir !== 0 || j.cliff !== 0 ||
      !Number.isInteger(j.sample) || j.sample < 1 || j.sample > 65535 ||
      !Number.isInteger(j.cm) || j.cm <= 0 || j.cm > 65535) return null;
  return { sample: j.sample, cm: j.cm };
}

export async function advise(env, previous, current) {
  if (!current || !previous || current.sample !== previous.sample % 65535 + 1) return null;
  const result = await env.AI.run(env.AI_MODEL, {
    messages: [
      { role: "system", content: "You express a rover's feelings. Two successive front ranges in cm, oldest first. For shrinking clearance choose thinking or surprised and cautious=true to scan earlier. For persistent tight quarters choose sad and cautious=true. For open and stable conditions choose happy. Return JSON only." },
      { role: "user", content: JSON.stringify([previous.cm, current.cm]) }
    ],
    response_format: { type: "json_schema", json_schema: schema },
    max_tokens: 48, temperature: 0
  });
  let value = result?.response ?? result?.choices?.[0]?.message?.content;
  if (typeof value === "string") {
    try { value = JSON.parse(value); } catch { return null; }
  }
  if (!emotions.includes(value?.emotion) || typeof value.cautious !== "boolean") return null;
  // Never forward model-provided command keys, durations, text, or topics.
  return { v: 1, id: "ai-" + current.sample, sample: current.sample,
    emotion: value.emotion, cautious: value.cautious || current.cm < previous.cm, ttl: 4 };
}

export default {
  async scheduled(event, env) {
    event.noRetry();
    const { MQTT_USER: username, MQTT_PASSWORD: password } = env;
    if (![username, password, env.MQTT_WSS_URL, env.DEVICE_ID].every(
      value => typeof value === "string" && value.trim().length > 0
    )) return;
    const url = new URL(env.MQTT_WSS_URL);
    const prefix = env.TOPIC_PREFIX || "kuku";
    if (url.protocol !== "wss:" || url.username || url.password ||
        ![prefix, env.DEVICE_ID].every(x => /^[a-zA-Z0-9_-]+$/.test(x))) throw Error("Invalid broker configuration");
    const base = prefix + "/" + env.DEVICE_ID;
    const auth = { username, password };
    const [a, b] = await readPair(url.href, base + "/telemetry", auth);
    const start = Date.now();
    let timer;
    try {
      const timeout = new Promise(resolve => { timer = setTimeout(() => resolve(null), 3000); });
      const advice = await Promise.race([timeout, advise(env, snapshot(a, env.DEVICE_ID), snapshot(b, env.DEVICE_ID))]);
      if (advice && Date.now() - start < 3000)
        await publishMqttWss(url.href, base + "/command", advice, { ...auth, timeoutMs: 1500 });
    } finally { clearTimeout(timer); }
  }
};
