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
if (process.env.CI === 'true' && !fs.existsSync(APP_TESTS))
  throw new Error('Build OpenMixAppTests in Release before running the integration suite');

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
  assert.equal(commandFor('marker', {}, STATE), null);
  assert.deepEqual(commandFor('marker', {}, { recording: true }), { path: 'marker/add', value: 1 });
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

const needsServer = { skip: !fs.existsSync(APP_TESTS) && 'OpenMixAppTests.exe not built' };
async function startOpenMix(t, ...options) {
  const openmix = spawn(APP_TESTS, ['--serve-remote', '6', '', ...options], { stdio: ['ignore', 'pipe', 'inherit'] });
  const exited = new Promise((resolve) => openmix.on('exit', resolve));
  t.after(async () => assert.equal(await exited, 0, 'clean server shutdown'));
  return new Promise((resolve, reject) => {
    let output = '';
    openmix.stdout.on('data', (d) => {
      output += d;
      const match = output.match(/serve-remote: http:\/\/127\.0\.0\.1:(\d+)\//);
      if (match) resolve(Number(match[1]));
    });
    exited.then((code) => reject(new Error(`serve-remote exited (${code})`)));
  });
}

test('end to end: Stream Deck key presses reach a real OpenMix and keys follow its state', needsServer, async (t) => {
  const openmixPort = await startOpenMix(t);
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
  client.send({ event: 'didReceiveGlobalSettings', payload: { settings: { port: openmixPort } } });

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
  const after = await box.next((m) => m.event === 'setFeedback' && m.context === 'D1' &&
    m.payload.value === '-3.0 dB', 'feedback after turning', 4000, from);
  await new Promise(resolve => setTimeout(resolve, 400));
  const state = await (await fetch('http://127.0.0.1:' + openmixPort + '/api/state')).json();
  assert.equal(state.strips[0].faderDb, -3, 'the server applied the dial turn');
  const updates = box.seen.slice(from).filter(m => m.event === 'setFeedback' && m.context === 'D1');
  const turned = updates.findIndex(m => m.payload.value === '-3.0 dB');
  assert.ok(turned >= 0 && updates.slice(turned).every(m => m.payload.value === '-3.0 dB'),
    'no rollback to an earlier value');
  assert.ok(after.payload.indicator.value < before.payload.indicator.value, 'turning left lowers the fader');

  // Only confirm a marker after the recorder has written it, and display the next number.
  const mark = { action: A + '.marker', context: 'K4', payload: { settings: {}, controller: 'Keypad' } };
  const record = { action: A + '.record', context: 'K5', payload: { settings: {}, controller: 'Keypad' } };
  client.send({ event: 'willAppear', ...mark });
  client.send({ event: 'willAppear', ...record });
  client.send({ event: 'keyDown', ...record });
  const markerTitle = (title) => (m) => m.event === 'setTitle' && m.context === 'K4' && m.payload.title === title;
  await box.next(markerTitle('Mark 1'), 'recording started');
  from = box.seen.length;
  client.send({ event: 'keyDown', ...mark });
  const confirmation = await box.next((m) => m.context === 'K4' && ['showAlert', 'showOk'].includes(m.event),
    'marker result', 4000, from);
  assert.equal(confirmation.event, 'showOk', 'marker saved immediately after starting a take');
  await box.next(markerTitle('Mark 2'), 'marker count increased', 4000, from);
  from = box.seen.length;
  client.send({ event: 'keyDown', ...record });
  await box.next(markerTitle('Marker'), 'recording stopped', 4000, from);

  // The command is accepted, but the actual save fails because replay is off.
  client.send({ event: 'keyDown', action: A + '.replay', context: 'K3', payload: { settings: {} } });
  await box.next((m) => m.event === 'showAlert' && m.context === 'K3', 'a failed replay save');
  assert.ok(!box.seen.some(m => m.event === 'showOk' && m.context === 'K3'), 'no premature save confirmation');

  // A key with nothing chosen yet shakes instead of sending.
  client.send({ event: 'keyDown', action: `${A}.scene`, context: 'K2', payload: { settings: {} } });
  await box.next((m) => m.event === 'showAlert' && m.context === 'K2', 'an alert for an unset key');
});


test('faders stay live during 3,000-track autosaves with a stalled phone', needsServer, async (t) => {
  const port = await startOpenMix(t, '--large-library');
  const url = 'ws://127.0.0.1:' + port + '/ws';
  const phone = new WebSocketClient(url + '?compact=1');
  const stalled = new WebSocketClient(url);
  const observer = new WebSocketClient(url + '?compact=1');
  const observed = [];
  observer.on('message', text => {
    const msg = JSON.parse(text);
    if (msg.type === 'state') observed.push(msg.state.strips[0].faderDb);
  });
  t.after(() => { phone.close(); stalled.close(); observer.close(); });
  const stream = { handlers: [] };
  const box = inbox(stream);
  phone.on('message', text => stream.handlers[0](JSON.parse(text)));
  stalled.once('message', () => stalled.socket.pause());
  const first = await box.next(m => m.type === 'state', 'initial state');
  assert.equal(first.state.media.tracks.length, 3000);
  const timings = [];
  for (let i = 1; i <= 32; ++i) {
    const start = performance.now();
    phone.send(JSON.stringify({ path: 'strip/1/fader', value: -i, id: i }));
    await box.next(m => m.type === 'state' && m.state.strips[0].faderDb === -i, 'updated fader');
    timings.push(performance.now() - start);
    await new Promise(resolve => setTimeout(resolve, 20));
  }
  assert.equal(stalled.socket.isPaused(), true);
  assert.ok(box.seen.some(m => m.type === 'state' && !m.state.media.tracks), 'unchanged catalog omitted');
  phone.send(JSON.stringify({ path: 'media/playlist', value: 1 }));
  const next = await box.next(m => m.type === 'state' && m.state.media.activePlaylistIndex === 1, 'Favorites');
  assert.deepEqual(next.state.media.tracks, [], 'a playlist change replaces the cached catalog');
  assert.ok(observed.includes(-32), 'the second active controller followed the fader');
  timings.sort((a, b) => a - b);
  t.diagnostic('Loopback state delivery (ms) median ' + timings[16].toFixed(1) + ', max ' + timings[31].toFixed(1));
  stalled.close();
  phone.close();
  observer.close();
});

test('phone Voice Pad readouts use the desktop editor units in every mode', () => {
  const page = fs.readFileSync(path.resolve(__dirname, '../../resources/remote/index.html'), 'utf8');
  const code = page.slice(page.indexOf('function readout('), page.indexOf('const LEGENDS='));
  const readout = new Function(code + ';return readout;')();
  const cases = [
    [0, -0.35, -0.25, 'Lo 35%', 'BRIGHTNESS', '75%'],
    [0, 0.025, -0.5, 'Hi 2.5%', 'BRIGHTNESS', '50%'],
    [0, 0, 0, 'Flat', 'BRIGHTNESS', '100%'],
    [0, 0.5, 0.25, 'Hi 50%', 'SLAPBACK ECHO', '25%'],
    [1, -0.2, 0.5, 'L 20%', 'STEREO WIDTH', '175%'],
    [1, 0, 1, 'Center', 'STEREO WIDTH', '200%'],
    [2, 0.5, 1 / 3, '75%', 'BOTTOM TO TOP', '66.67%'],
    [2, -1, 1, '0%', 'BOTTOM TO TOP', '100%'],
    [3, 1, -0.5, 'R 100%', 'ROOM DISTANCE', '25%'],
    [4, 0.5, -0.5, 'R 45°', 'DISTANCE / FR', '50%'],
    [4, 0, 0, '0°', 'DISTANCE / CENTER', '0%'],
    [4, 0, 1, '180°', 'DISTANCE / RC', '100%'],
  ];
  for (const [mode, x, y, ...expected] of cases)
    assert.deepEqual(readout(mode, x, y).slice(1), expected);
});

test('phone applies each channel lock independently and clears stale locks', () => {
  const page = fs.readFileSync(path.resolve(__dirname, '../../resources/remote/index.html'), 'utf8');
  const code = page.slice(page.indexOf('function syncLocks('), page.indexOf('function syncFxKeys('));
  const sync = new Function(code + ';return syncLocks;')();
  const controls = {};
  const el = { querySelectorAll: selectors => selectors.split(',').map(k => controls[k] ??= {}) };
  const expected = { '.fdr': 1, '.fdb': 1, '.nudge': 1, '.mute': 2, '[data-fx]': 8,
                     '.kmono': 8, '.inv': 8, '.gn': 32, '.gdb': 32, '.solo': 64 };
  for (let mask = 0; mask < 128; ++mask) {
    sync(el, { controlLocks: mask });
    for (const [key, bit] of Object.entries(expected))
      assert.equal(controls[key].disabled, !!(mask & bit), key + ' mask ' + mask);
  }
  sync(el, {});
  assert.ok(Object.values(controls).every(c => !c.disabled));
});

test('phone mirrors individual FX controls and restores them when the desk changes', () => {
  const page = fs.readFileSync(path.resolve(__dirname, '../../resources/remote/index.html'), 'utf8');
  const code = page.slice(page.indexOf('function syncFxKeys('), page.indexOf('function syncStrip('));
  const sync = new Function('press', code + ';return syncFxKeys;')((button, on) => { button.on = on; });
  const buttons = ['eq', 'comp', 'lim', 'norm'].map(fx => ({ dataset: { fx } }));
  const el = { querySelectorAll: () => buttons };
  const fx = { eq: true, comp: true, lim: false };
  assert.equal(sync(el, { fx, hiddenFx: ['eq'] }), 1);
  assert.ok(buttons[0].hidden && buttons[0].on);
  assert.equal(sync(el, { fx }), 2);
  assert.ok(buttons.every(b => !b.hidden));
  sync(el, { hideProcessing: true, hiddenFx: ['norm'] });
  assert.deepEqual(buttons.map(b => b.hidden), [true, true, false, true]);
  sync(el, { hiddenFx: ['comp', 'lim'] });
  assert.deepEqual(buttons.map(b => b.hidden), [false, true, true, false]);
});

test('phone PIN retry cancels stale reconnects and ignores late poll replies', async () => {
  const page = fs.readFileSync(path.resolve(__dirname, '../../resources/remote/index.html'), 'utf8').replaceAll('\r', '');
  const code = page.slice(page.indexOf('function startPolling()'), page.indexOf('\nconnectWs();poll();'));
  const sockets = [], retries = new Set();
  let resolvePoll, prompts = 0;
  const connection = new Function('WebSocket', 'setTimeout', 'clearTimeout', 'fetch', 'showPin',
    "let ws=null,pollTimer=null,reconnectTimer=null,state=null,pin='',failures=0;" +
    "const location={host:'localhost'},setConn=()=>{},hidePin=()=>{},authHeaders=()=>({});" +
    code + ';return {connectWs,poll};')(
    class { constructor() { sockets.push(this); } close() { this.onclose?.(); } },
    fn => { retries.add(fn); return fn; }, fn => retries.delete(fn),
    () => new Promise(resolve => { resolvePoll = resolve; }), () => ++prompts);
  connection.connectWs();
  connection.poll();
  sockets[0].onclose();
  assert.equal(retries.size, 1);
  connection.connectWs();
  sockets[1].readyState = 1;
  sockets[1].onopen();
  assert.equal(retries.size, 0);
  assert.equal(sockets[0].onmessage, null);
  resolvePoll({ status: 401 });
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(prompts, 0);
});

test('phone surfaces rate-limit wait time on HTTP 429', async () => {
  const page = fs.readFileSync(path.resolve(__dirname, '../../resources/remote/index.html'), 'utf8').replaceAll('\r', '');
  const limitFn = page.slice(page.indexOf('function pinLimitMsg('), page.indexOf("$('pinForm').addEventListener"));
  const pollCode = page.slice(page.indexOf('function startPolling()'), page.indexOf('\nconnectWs();poll();'));
  let shown;
  const run = new Function('fetch', 'showPin',
    "let ws=null,pollTimer=null,reconnectTimer=null,state=null,pin='',failures=0;" +
    "const location={host:'localhost'},setConn=()=>{},hidePin=()=>{},authHeaders=()=>({});" +
    limitFn + '\n' + pollCode + ';return poll;')(
    async () => ({ status: 429, headers: { get: k => k === 'Retry-After' ? '15' : null } }),
    msg => { shown = msg; });
  run();
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(shown, 'Too many wrong PIN attempts. Try again in 15s.');
});

test('phone pads release the original page and pointer exactly once', () => {
  const source = fs.readFileSync(path.resolve(__dirname, '../../resources/remote/index.html'), 'utf8').replaceAll('\r', '');
  const script = source.match(/<script>([\s\S]*?)<\/script>/);
  assert.ok(script, 'embedded script is present');
  assert.doesNotThrow(() => new Function(script[1]), 'complete phone script parses');
  const section = source.slice(source.indexOf('// Soundboard\nfunction setPage'), source.indexOf('function renderScenes'));
  const sent = [], elements = {}, windowEvents = {};
  function element() {
    return {
      setPointerCapture() {}, classList: { toggle() {} }, setAttribute() {}, style: {}, children: [],
      appendChild(el) { this.children.push(el); }, querySelector: element,
      addEventListener(name, fn) { this[name] = fn; },
    };
  }
  const $ = id => elements[id] ??= element();
  const window = { addEventListener(name, fn) { (windowEvents[name] ??= []).push(fn); } };
  const noop = () => {};
  const start = new Function('document', 'window', '$', 'cmd', 'press', 'bindSlider', 'setSlider', 'fmtDb',
    'let sbPage=0,state={},activeDrag=null;\n' + section + '\nrenderSoundboard();');
  start({createElement: element}, window, $, path => sent.push(path), noop, noop, noop, noop);
  const pad = $('pads').children[0];
  pad.pointerdown({ pointerId: 1 });
  $('pg1').onclick();
  pad.pointerdown({ pointerId: 2 });
  pad.pointercancel({ pointerId: 1 });
  pad.lostpointercapture({ pointerId: 1 });
  pad.pointerup({ pointerId: 2 });
  assert.deepEqual(sent, ['1/play','11/play','1/release','11/release'].map(path => '/openmix/soundboard/' + path));
  pad.pointerdown({ pointerId: 3 });
  for (const fn of windowEvents.pagehide) fn();
  assert.equal(sent.at(-1), '/openmix/soundboard/11/release');
  const key = { key: 'Enter', preventDefault() {} };
  const from = sent.length;
  pad.keydown(key);
  pad.keydown({ ...key, repeat: true });
  pad.blur();
  pad.keyup(key);
  assert.deepEqual(sent.slice(from), ['/openmix/soundboard/11/play', '/openmix/soundboard/11/release']);
});

test('phone scrubber maps elapsed time back to the trimmed source at each playback speed', () => {
  const source = fs.readFileSync(path.resolve(__dirname, '../../resources/remote/index.html'), 'utf8');
  const bind = source.slice(source.indexOf("bindSlider($('mdScrub')"), source.indexOf("$('mdPl').onchange"));
  const render = source.slice(source.indexOf('const dur=m.durationSec'), source.indexOf("press($('mdPlay')"));
  const state = { media: { trimStartSec: 10, positionSec: 20 } };
  const sent = [], elements = {};
  const $ = id => elements[id] ??= {};
  const init = new Function('state', '$', 'cmd', 'bindSlider', 'setSlider', 'fmtTime',
    bind + '\nreturn () => {const m=state.media,activeDrag=null;\n' + render + '\n};');
  const draw = init(state, $, (path, value) => sent.push([path, value]),
    (el, key, input) => { el.input = input; }, (el, key, v) => { el.value = v; }, v => v);
  for (const speed of [0.5, 1, 2]) {
    Object.assign(state.media, { speed, durationSec: 20 / speed });
    draw();
    assert.equal($('mdScrub').value, 10 / speed);
    assert.equal($('mdPos').textContent, 10 / speed);
    $('mdScrub').input($('mdScrub').max);
    assert.deepEqual(sent.pop(), ['/openmix/media/seek', 30]);
  }
});
