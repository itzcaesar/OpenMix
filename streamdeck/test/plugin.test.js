'use strict';
// node --test streamdeck/test/plugin.test.js
// The end-to-end test runs the real plugin between a fake Stream Deck and the real OpenMix remote
// server (OpenMixAppTests --serve-remote, built by CMake); it is skipped when that exe isn't built.
const test = require('node:test');
const assert = require('node:assert/strict');
const net = require('node:net');
const crypto = require('node:crypto');
const path = require('node:path');
const fs = require('node:fs');
const { spawn } = require('node:child_process');

const PLUGIN_DIR = path.join(__dirname, '..', 'io.github.itzcaesar.openmix.sdPlugin');
const { FrameParser, encodeFrame, GUID, WebSocketClient } = require(path.join(PLUGIN_DIR, 'bin', 'ws.js'));
const { commandFor, viewFor, listsFor, applyCommand } = require(path.join(PLUGIN_DIR, 'bin', 'actions.js'));

const APP_TESTS = path.join(__dirname, '..', '..', 'build', 'OpenMixAppTests_artefacts', 'Release', 'OpenMixAppTests.exe');
const OPENMIX_PORT = 18970;   // fixed in AppTests --serve-remote

// A one-connection WebSocket server, enough to stand in for Stream Deck.
function startServer(onClient) {
  return new Promise((resolve) => {
    const server = net.createServer((socket) => {
      let head = Buffer.alloc(0);
      const parser = new FrameParser((opcode, payload) => opcode === 1 && client.emit(payload.toString('utf8')));
      const client = {
        handlers: [],
        emit(text) { for (const h of this.handlers) h(JSON.parse(text)); },
        send: (msg) => socket.write(encodeFrame(1, JSON.stringify(msg), false)),
        socket,
      };
      socket.on('data', (chunk) => {
        if (head === null) return parser.push(chunk);
        head = Buffer.concat([head, chunk]);
        const end = head.indexOf('\r\n\r\n');
        if (end < 0) return;
        const key = /sec-websocket-key:\s*(\S+)/i.exec(head.toString('latin1'))[1];
        const accept = crypto.createHash('sha1').update(key + GUID).digest('base64');
        socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
        const rest = head.subarray(end + 4);
        head = null;
        onClient(client);
        if (rest.length) parser.push(rest);
      });
      socket.on('error', () => {});
    });
    server.listen(0, '127.0.0.1', () => resolve(server));
  });
}

// Collects messages and waits for the first one (from now on, or already seen) matching a test.
function inbox(client) {
  const seen = [];
  const waiters = [];
  client.handlers.push((msg) => {
    seen.push(msg);
    for (const w of [...waiters]) if (w.match(msg)) { waiters.splice(waiters.indexOf(w), 1); w.resolve(msg); }
  });
  return {
    seen,
    next(match, what, timeoutMs = 4000, fromIndex = seen.length) {
      const hit = seen.slice(fromIndex).find(match);
      if (hit) return Promise.resolve(hit);
      return new Promise((resolve, reject) => {
        const w = { match, resolve };
        waiters.push(w);
        setTimeout(() => { if (waiters.includes(w)) reject(new Error(`timed out waiting for ${what}`)); }, timeoutMs);
      });
    },
  };
}

test('frames survive any split of the byte stream, masked or not, short or long, fragmented', () => {
  for (const mask of [false, true]) {
    for (const size of [0, 5, 125, 126, 300, 65535, 70000]) {
      const text = 'x'.repeat(size);
      const bytes = encodeFrame(1, text, mask);
      const got = [];
      const parser = new FrameParser((op, p) => got.push([op, p.toString()]));
      for (let i = 0; i < bytes.length; i += 7) parser.push(bytes.subarray(i, i + 7));
      assert.deepEqual(got, [[1, text]], `size ${size}, mask ${mask}`);
    }
  }
  // A message in two frames (FIN off, then a continuation), with a ping between them.
  const first = encodeFrame(1, 'hello ', false);
  first[0] &= 0x7f;
  const cont = encodeFrame(0, 'world', false);
  const got = [];
  const parser = new FrameParser((op, p) => got.push([op, p.toString()]));
  parser.push(Buffer.concat([first, encodeFrame(9, 'p', false), cont]));
  assert.deepEqual(got, [[9, 'p'], [1, 'hello world']]);
});

test('the client says why a refused handshake failed', async () => {
  const server = net.createServer((s) => s.once('data', () => s.end('HTTP/1.1 401 Unauthorized\r\n\r\n')));
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  const reason = await new Promise((resolve) => {
    new WebSocketClient(`ws://127.0.0.1:${server.address().port}/ws`).on('close', resolve);
  });
  server.close();
  assert.equal(reason, 'pin rejected');
});

const STATE = {
  strips: [{ index: 1, name: 'Mic', faderDb: -6, mute: false }, { index: 3, name: 'Music', faderDb: 0, mute: true }],
  buses: [{ name: 'A1', displayName: 'Phones', faderDb: -60, mute: false }],
  scenes: ['Talk', 'Game'],
  currentScene: 1,
  recording: false,
  soundboardNames: ['Airhorn', ''],
  soundboardPlaying: [false, true],
};

test('commands follow the settings and the current state', () => {
  assert.deepEqual(commandFor('mute', { target: 'strip:1' }, STATE), { path: 'strip/1/mute', value: 1 });
  assert.deepEqual(commandFor('mute', { target: 'strip:3' }, STATE), { path: 'strip/3/mute', value: 0 });
  assert.deepEqual(commandFor('mute', { target: 'bus:a1' }, STATE), { path: 'bus/A1/mute', value: 1 });
  assert.equal(commandFor('mute', { target: 'strip:2' }, STATE), null, 'a strip that is not on the desk');
  assert.deepEqual(commandFor('fader', { target: 'strip:1', db: '-12' }, STATE), { path: 'strip/1/fader', value: -12 });
  assert.deepEqual(commandFor('fader', { target: 'strip:1', mode: 'nudge', step: '-3' }, STATE), { path: 'strip/1/fader', value: -9 });
  assert.deepEqual(commandFor('fader', { target: 'strip:3' }, STATE, { ticks: 20 }), { path: 'strip/3/fader', value: 12 }, 'clamped');
  assert.deepEqual(commandFor('fader', { target: 'bus:A1', step: 2 }, STATE, { ticks: -1 }), { path: 'bus/A1/fader', value: -60 });
  assert.deepEqual(commandFor('fader', { target: 'strip:1' }, STATE, { press: true }), { path: 'strip/1/mute', value: 1 });
  assert.deepEqual(commandFor('scene', { scene: '2' }, STATE), { path: 'scene/2', value: 1 });
  assert.equal(commandFor('scene', { scene: '3' }, STATE), null);
  assert.deepEqual(commandFor('pad', { pad: 2 }, STATE, { release: true }), { path: 'soundboard/2/release', value: 1 });
  assert.deepEqual(commandFor('record', {}, STATE), { path: 'record', value: 1 });
  assert.deepEqual(commandFor('replay', {}, null), { path: 'replay/save', value: 1 });
  assert.deepEqual(commandFor('command', { path: ' monitor/dim ', value: '0' }, STATE), { path: 'monitor/dim', value: 0 });
  assert.equal(commandFor('command', { path: '' }, STATE), null);
});

test('quick dial clicks and double presses build on each other before OpenMix answers', () => {
  const state = structuredClone(STATE);
  for (let i = 0; i < 3; i++) applyCommand(state, commandFor('fader', { target: 'strip:1', step: 1 }, state, { ticks: -1 }));
  assert.equal(state.strips[0].faderDb, -9);
  applyCommand(state, commandFor('mute', { target: 'bus:a1' }, state));
  assert.deepEqual(commandFor('mute', { target: 'bus:A1' }, state), { path: 'bus/A1/mute', value: 0 }, 'the second press unmutes');
  applyCommand(state, commandFor('record', {}, state));
  assert.equal(state.recording, true);
  applyCommand(state, { path: 'scene/1', value: 1 });   // anything else leaves the copy alone
  assert.equal(state.currentScene, STATE.currentScene);
});

test('keys show names and light up from the state', () => {
  assert.deepEqual(viewFor('mute', { target: 'strip:3' }, STATE), { title: 'Music', state: 1 });
  assert.deepEqual(viewFor('mute', { target: 'strip:1' }, null), { title: 'Offline', state: 0 });
  assert.equal(viewFor('fader', { target: 'bus:A1' }, STATE).feedback.value, '-inf');
  assert.equal(viewFor('fader', { target: 'strip:1' }, STATE).title, 'Mic\n-6.0 dB');
  assert.deepEqual(viewFor('scene', { scene: 2 }, STATE), { title: 'Game', state: 1 });
  assert.deepEqual(viewFor('pad', { pad: 2 }, STATE), { title: 'A2', state: 1 }, 'an unnamed pad shows its page and number');
  const lists = listsFor(STATE);
  assert.deepEqual(lists.targets.map((t) => t.value), ['strip:1', 'strip:3', 'bus:A1']);
  assert.deepEqual(lists.scenes[1], { value: 2, label: '2 · Game' });
});

test('end to end: Stream Deck key presses reach a real OpenMix and keys follow its state', { skip: !fs.existsSync(APP_TESTS) && 'OpenMixAppTests.exe not built' }, async (t) => {
  // Never kill it: AppTests puts the user's %APPDATA%\OpenMix settings back only on a clean exit,
  // so it serves for a few seconds and the test waits for it to stop on its own.
  const openmix = spawn(APP_TESTS, ['--serve-remote', '6'], { stdio: ['ignore', 'pipe', 'inherit'] });
  const exited = new Promise((resolve) => openmix.on('exit', resolve));
  t.after(() => exited);
  await new Promise((resolve, reject) => {
    openmix.stdout.on('data', (d) => /serve-remote: http/.test(d) && resolve());
    exited.then((code) => reject(new Error(`serve-remote exited (${code})`)));
  });

  let sd;
  const connected = new Promise((resolve) => { sd = resolve; });
  const server = await startServer((client) => sd(client));
  t.after(() => server.close());
  const plugin = spawn(process.execPath, [path.join(PLUGIN_DIR, 'bin', 'plugin.js'),
    '-port', String(server.address().port), '-pluginUUID', 'PLUGIN', '-registerEvent', 'registerPlugin', '-info', '{}'],
    { stdio: 'inherit' });
  t.after(() => plugin.kill());

  const client = await connected;
  const box = inbox(client);
  await box.next((m) => m.event === 'registerPlugin' && m.uuid === 'PLUGIN', 'registration');
  await box.next((m) => m.event === 'getGlobalSettings', 'getGlobalSettings');
  client.send({ event: 'didReceiveGlobalSettings', payload: { settings: { port: OPENMIX_PORT } } });

  // The settings panel learns the desk's channels once OpenMix is connected.
  const A = 'io.github.itzcaesar.openmix';
  client.send({ event: 'propertyInspectorDidAppear', action: `${A}.mute`, context: 'K1', payload: {} });
  const lists = await box.next((m) => m.event === 'sendToPropertyInspector' && m.payload.connected, 'channel lists');
  const strip = lists.payload.targets.find((x) => x.value.startsWith('strip:'));
  assert.ok(strip, 'OpenMix lists at least one input');
  const name = strip.label.split(' · ')[1];

  client.send({ event: 'willAppear', action: `${A}.mute`, context: 'K1', payload: { settings: { target: strip.value }, controller: 'Keypad' } });
  await box.next((m) => m.event === 'setTitle' && m.context === 'K1' && m.payload.title === name, 'the strip name on the key');

  let from = box.seen.length;
  client.send({ event: 'keyDown', action: `${A}.mute`, context: 'K1', payload: { settings: { target: strip.value } } });
  await box.next((m) => m.event === 'setState' && m.context === 'K1' && m.payload.state === 1, 'the key lit after muting', 4000, from);
  from = box.seen.length;
  client.send({ event: 'keyDown', action: `${A}.mute`, context: 'K1', payload: { settings: { target: strip.value } } });
  await box.next((m) => m.event === 'setState' && m.context === 'K1' && m.payload.state === 0, 'the key dark after unmuting', 4000, from);

  // A dial moves the fader by the step per click and shows the level on its screen.
  client.send({ event: 'willAppear', action: `${A}.fader`, context: 'D1', payload: { settings: { target: strip.value, step: 1 }, controller: 'Encoder' } });
  const before = await box.next((m) => m.event === 'setFeedback' && m.context === 'D1', 'dial feedback');
  from = box.seen.length;
  client.send({ event: 'dialRotate', action: `${A}.fader`, context: 'D1', payload: { settings: { target: strip.value, step: 1 }, ticks: -3 } });
  const after = await box.next((m) => m.event === 'setFeedback' && m.context === 'D1', 'feedback after turning', 4000, from);
  assert.notEqual(after.payload.value, before.payload.value);
  assert.ok(after.payload.indicator.value < before.payload.indicator.value, 'turning left lowers the fader');

  // A key with nothing chosen yet shakes instead of sending.
  client.send({ event: 'keyDown', action: `${A}.scene`, context: 'K2', payload: { settings: {} } });
  await box.next((m) => m.event === 'showAlert' && m.context === 'K2', 'an alert for an unset key');
});
