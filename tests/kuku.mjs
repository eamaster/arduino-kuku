import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import vm from 'node:vm';
import advisor, {snapshot, advise} from '../cloudflare/worker/src/advisor.js';
import {decoder} from '../cloudflare/worker/src/telemetry.js';
import {encodeRemainingLength} from '../cloudflare/worker/src/mqtt.js';

const reading = {v:1, id:'unit', mode:'auto', st:'D', ir:0, hole:0, cliff:0, cm:60, sample:8, ssid:'private'};
test('only successive, safe AUTO samples influence bounded advice', async () => {
  for (const bad of [{mode:'manual'}, {cliff:1}, {cm:0}, {id:'other'}, {st:'H'}])
    assert.equal(snapshot({...reading,...bad}, 'unit'), null);
  const a = snapshot(reading, 'unit'), b = {cm:31, sample:9};
  assert.deepEqual(a, {cm:60, sample:8});
  const answer = response => ({AI:{run:async () => ({response})}});
  assert.equal(await advise({}, a, a), null);
  assert.equal(await advise(answer('junk'), a,b), null);
  assert.equal(await advise(answer({emotion:'drive',cautious:true}), a,b), null);
  assert.deepEqual(await advise(answer({emotion:'thinking', cautious:false, action:'fwd'}), a,b),
    {v:1,id:'ai-9',sample:9,emotion:'thinking',cautious:true,ttl:4});
});

test('MQTT handles split and coalesced packets and skips retained data', () => {
  const topic = 'kuku/unit/telemetry', got = [];
  const body = [0,topic.length,...Buffer.from(topic),...Buffer.from(JSON.stringify(reading))];
  const packet = [...encodeRemainingLength(body.length),...body];
  const read = decoder(topic, (_,data) => got.push(data));
  read(Uint8Array.from([49,...packet,48,packet[0]]));
  read(Uint8Array.from([...packet.slice(1),48,...packet]));
  assert.deepEqual(got,[reading,reading]);
});

test('status requires a matching live event and reports timeouts', () => {
  const html = readFileSync(new URL('../cloudflare/dashboard/index.html',import.meta.url),'utf8');
  const code = html.split('<script>').at(-1).split('</script>')[0];
  const nodes = {}, events = {};
  let sent, timeout;
  const client = {connected:true,on:(k,f)=>events[k]=f,
    subscribe:(topics,opts,cb)=>cb(null,topics.map(()=>({qos:0}))),
    publish:(topic,s)=>sent=JSON.parse(s)};
  const context = vm.createContext({window:{addEventListener(){}}, localStorage:{getItem(){}},
    document:{getElementById:id=>nodes[id]??={}}, mqtt:{connect:()=>client},crypto,
    TextEncoder, TextDecoder, clearTimeout(){}, setTimeout:f=>timeout=f,console});
  vm.runInContext(code,context);
  vm.runInContext("Object.assign(config,{deviceId:'unit',brokerUrl:'wss://example.org',username:crypto.randomUUID(),password:crypto.randomUUID()});drawRadar=()=>{};connectMqtt()",context);
  events.connect();
  context.queryStatus();
  const reply = (id,retain=false)=>events.message('kuku/unit/event',JSON.stringify({...sent,id,ok:true,status:true,mode:'auto',spd:0,cm:31}),{retain});
  reply('wrong');
  reply(sent.id,true);
  assert.equal(nodes.btnQueryStatus.disabled,true);
  reply(sent.id);
  assert.match(nodes.lcdBubble.textContent,/Speed: 0/);
  assert.equal(nodes.btnQueryStatus.disabled,false);
  context.queryStatus();
  timeout();
  assert.match(nodes.lcdBubble.textContent,/No robot reply/);
});

test('advisor skips missing settings and rejects credentials in the URL before connecting', async () => {
  const settings = { MQTT_USER: crypto.randomUUID(), MQTT_PASSWORD: crypto.randomUUID(),
    MQTT_WSS_URL: 'wss://example.invalid/mqtt', DEVICE_ID: 'unit' };
  const event = { noRetry() {} };
  for (const key of Object.keys(settings)) {
    for (const value of [undefined, '', '  ']) {
      await advisor.scheduled(event, {...settings, [key]:value});
    }
  }
  for (const url of ['ws://example.invalid', 'wss://user@example.invalid', 'wss://:' + crypto.randomUUID() + '@example.invalid']) {
    await assert.rejects(advisor.scheduled(event, {...settings, MQTT_WSS_URL:url}), /Invalid broker configuration/);
  }
});

test('LM35 temperature calibration commands resolve accurately', async () => {
  const { resolveCommand, sanitizeLcdText } = await import('../cloudflare/worker/src/commands.js');
  assert.deepEqual(resolveCommand('temp').payload, { v: 1, cmd: 'temp' });
  assert.deepEqual(resolveCommand('caltemp 24.5').payload, { v: 1, cmd: 'temp', actualDeci: 245 });
  assert.deepEqual(resolveCommand('calibrate temperature to 23.2').payload, { v: 1, cmd: 'temp', actualDeci: 232 });
  assert.deepEqual(resolveCommand('temp offset -4.5').payload, { v: 1, cmd: 'temp', offsetDeci: -45 });
  assert.deepEqual(resolveCommand('temp reset').payload, { v: 1, cmd: 'temp', reset: true });
  assert.equal(sanitizeLcdText('T:24.0C\nOK 🚀'), 'T:24.0C|OK');
});
