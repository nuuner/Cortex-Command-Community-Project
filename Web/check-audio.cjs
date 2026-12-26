// Run with node Web/check-audio.cjs. Simulate iOS audio interruptions without a phone.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');

function setup() {
  let now = 0, lib;
  const events = {};
  const listen = (name, handler) => { events[name] = handler; };
  class Context {
    state = 'suspended';
    currentTime = 0;
    resumes = 0;
    suspends = 0;
    async resume() { this.resumes++; this.state = 'running'; }
    async suspend() { this.suspends++; this.state = 'suspended'; }
    async close() { this.state = 'closed'; }
  }
  class Node {
    connect(node) { return node; }
    disconnect() {}
  }
  const env = {
    addToLibrary: value => { lib = value; }, addEventListener: listen,
    document: { hidden: false, addEventListener: listen }, performance: { now: () => now },
    AudioContext: Context, DynamicsCompressorNode: Node, GainNode: Node, BiquadFilterNode: Node,
    console,
  };
  vm.runInNewContext(fs.readFileSync(__dirname + '/audio.js', 'utf8'), env);
  const audio = env.WebAudio = lib.$WebAudio;
  audio.init();
  const poll = (ms = 0) => { now += ms; return lib.webAudioReady(); };
  const play = () => {
    events.pointerup();
    audio.ctx.currentTime += 0.1;
    assert.equal(poll(), 1);
  };
  return { audio, env, events, document: env.document, poll, play };
}

test('waits for activation, and never starts sound while hidden', () => {
  const { audio, document, events, poll, play } = setup();
  assert.equal(poll(5000), 0);
  assert.equal(audio.ctx.resumes, 0);
  play();
  document.hidden = true;
  events.visibilitychange();
  events.pointerdown();
  assert.equal(poll(6000), 0);
  assert.equal(audio.ctx.resumes, 1);
  document.hidden = false;
  events.visibilitychange();
  audio.ctx.currentTime += 0.1;
  assert.equal(poll(), 1);
});

test('visible interruption stops new sounds and retries without a tap', () => {
  const { audio, poll, play } = setup();
  play();
  audio.ctx.state = 'interrupted';
  assert.equal(poll(100), 0);
  assert.equal(audio.ctx.resumes, 2);
  audio.ctx.currentTime += 0.1;
  assert.equal(poll(100), 1);
});

test('a frozen running clock gets a restart before replacing the context', async () => {
  const { audio, poll, play } = setup();
  play();
  const ctx = audio.ctx;
  assert.equal(poll(100), 1);
  assert.equal(poll(1400), 0);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(ctx.suspends, 1);
  assert.equal(ctx.resumes, 2);
  ctx.currentTime += 0.1;
  assert.equal(poll(100), 1);
  assert.equal(audio.ctx, ctx);
});

test('a persistent stall replaces the mixer once and waits for progress', async () => {
  const { audio, poll, play } = setup();
  play();
  const old = audio.ctx;
  assert.equal(poll(1500), 0);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(poll(3500), 0);
  const replacement = audio.ctx;
  assert.notEqual(replacement, old);
  assert.equal(old.state, 'closed');
  assert.equal(poll(5000), 0);
  assert.equal(audio.ctx, replacement);
  replacement.currentTime += 0.1;
  assert.equal(poll(100), 1);
});

test('a stalled resume cannot leave the mixer suspended forever', () => {
  const { audio, poll, play } = setup();
  play();
  const old = audio.ctx;
  old.state = 'suspended';
  old.resume = () => new Promise(() => {});
  assert.equal(poll(100), 0);
  assert.equal(poll(4000), 0);
  assert.notEqual(audio.ctx, old);
});

test('an old callback cannot remove the replacement sound', () => {
  const { audio, poll, play } = setup();
  play();
  let stopped = 0;
  const old = { source: { stop: () => stopped++ }, gain: { disconnect() {} } };
  audio.voices.set(3, old);
  audio.ctx.state = 'interrupted';
  assert.equal(poll(100), 0);
  assert.equal(stopped, 1);
  assert.equal(audio.voices.size, 0);
  const replacement = {};
  audio.voices.set(3, replacement);
  audio.finish(3, old);
  assert.equal(audio.voices.get(3), replacement);
});

test('failed downloads can be retried', async () => {
  const { audio, env } = setup();
  env.fetch = async () => ({ ok: false, status: 503 });
  await assert.rejects(audio.load('example'), /503/);
  env.fetch = async () => ({ ok: true, arrayBuffer() {} });
  const buffer = { length: 10, numberOfChannels: 1 };
  audio.ctx.decodeAudioData = async () => buffer;
  assert.equal(await audio.load('example'), buffer);
});
