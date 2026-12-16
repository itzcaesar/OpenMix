'use strict';
// OpenMix for Stream Deck. Stream Deck starts this with
//   -port <n> -pluginUUID <id> -registerEvent <name> -info <json>
// It joins Stream Deck's WebSocket on that port and OpenMix's remote WebSocket
// (ws://<host>:<port>/ws, Settings > Remote & Integrations in OpenMix), sends a command per key
// press or dial turn, and lights keys from the state OpenMix pushes back.
const { WebSocketClient } = require('./ws');
const { commandFor, viewFor, listsFor, applyCommand } = require('./actions');

const PLUGIN = 'io.github.itzcaesar.openmix';
const RETRY_MS = 3000;

const args = {};
for (let i = 2; i + 1 < process.argv.length; i += 2) args[process.argv[i].replace(/^-/, '')] = process.argv[i + 1];

const contexts = new Map();   // key or dial -> { uuid, action, settings, controller, shown }
let globals = { host: '127.0.0.1', port: 8080, pin: '' };
let mix = null;               // the OpenMix connection
let mixState = null;          // its latest state, null while offline
let mixError = 'connecting';
let retryTimer = null;
let visiblePi = null;         // the key whose settings are open in Stream Deck
let lastListsJson = '';
let nextRequestId = 0;
const pending = new Map();
const confirmations = new Map();

function resetPending() {
  for (const p of pending.values()) clearTimeout(p.timer);
  for (const c of confirmations.values()) clearTimeout(c.timer);
  pending.clear();
  confirmations.clear();
}

// A preceding mute update may arrive after a dial turn. Preserve just the
// edited field until the server reflects the edit, or its deadline expires.
function reconcile(state) {
  for (const [path, p] of pending) {
    const [kind, id, field] = path.split('/');
    const list = kind === 'strip' ? state.strips : state.buses;
    const item = list?.find(x => String(kind === 'strip' ? x.index : x.name).toLowerCase() === id.toLowerCase());
    const current = field === 'fader' ? item?.faderDb : Number(item?.mute);
    if (!item || Math.abs(current - p.cmd.value) < 0.001) {
      clearTimeout(p.timer);
      pending.delete(path);
    } else {
      p.latest = current;
      applyCommand(state, p.cmd);
    }
  }
}

const sd = new WebSocketClient(`ws://127.0.0.1:${args.port}`, { timeoutMs: 10000 });
const toSd = (msg) => sd.send(JSON.stringify(msg));
const log = (message) => toSd({ event: 'logMessage', payload: { message: `OpenMix: ${message}` } });

sd.on('open', () => {
  toSd({ event: args.registerEvent, uuid: args.pluginUUID });
  toSd({ event: 'getGlobalSettings', context: args.pluginUUID });   // the answer starts the OpenMix connection
});
sd.on('message', (text) => {
  let msg;
  try { msg = JSON.parse(text); } catch { return; }
  handleStreamDeck(msg);
});
sd.on('close', () => process.exit(0));   // Stream Deck quit or restarted the plugin

function handleStreamDeck(msg) {
  const { event, context, payload = {} } = msg;
  if (event === 'didReceiveGlobalSettings') {
    const s = payload.settings || {};
    const next = { host: String(s.host || '127.0.0.1').trim(), port: Number(s.port) || 8080, pin: String(s.pin || '').trim() };
    const changed = !mix || JSON.stringify(next) !== JSON.stringify(globals);
    globals = next;
    if (changed) connectMix();
    return;
  }
  if (event === 'willDisappear') {
    contexts.delete(context);
    return;
  }
  if (event === 'propertyInspectorDidDisappear') {
    if (visiblePi === context) visiblePi = null;
    return;
  }
  if (!msg.action || !context) return;

  // Every key and dial event carries the action's current settings.
  let c = contexts.get(context);
  if (!c) contexts.set(context, (c = { uuid: msg.action, action: msg.action.slice(PLUGIN.length + 1), settings: {}, shown: {} }));
  if (payload.settings) c.settings = payload.settings;
  if (payload.controller) c.controller = payload.controller;

  switch (event) {
    case 'willAppear':
    case 'didReceiveSettings':
      c.shown = {};
      render(context, c);
      break;
    case 'keyDown':
      press(context, c, {});
      break;
    case 'keyUp':
      if (c.action === 'pad') press(context, c, { release: true }, true);   // Hold-mode pads stop on release
      break;
    case 'dialRotate':
      press(context, c, { ticks: Number(payload.ticks) || 0 });
      break;
    case 'dialDown':
    case 'touchTap':
      press(context, c, { press: true });
      break;
    case 'propertyInspectorDidAppear':
      visiblePi = context;
      sendLists(context, c, true);
      break;
    case 'sendToPlugin':
      if (payload.event === 'getLists') sendLists(context, c, true);
      break;
  }
}

function press(context, c, input, quiet = false) {
  const cmd = commandFor(c.action, c.settings, mixState, input);
  if (!cmd || !mix || !mix.open || !mixState) {
    if (!quiet) toSd({ event: 'showAlert', context });
    return;
  }
  const id = ++nextRequestId;
  mix.send(JSON.stringify({ ...cmd, id }));
  if (/^(strip|bus)\/[^/]+\/(fader|mute)$/.test(cmd.path)) {
    clearTimeout(pending.get(cmd.path)?.timer);
    const edit = { cmd, timer: setTimeout(() => {
      pending.delete(cmd.path);
      if (mixState && Number.isFinite(edit.latest)) {
        applyCommand(mixState, { path: cmd.path, value: edit.latest });
        renderAll();
      }
    }, 1200) };
    pending.set(cmd.path, edit);
  }
  if (c.action === 'replay' || c.action === 'marker' || c.action === 'command') {
    const replay = cmd.path.endsWith('replay/save');
    const timer = setTimeout(() => {
      confirmations.delete(id);
      toSd({ event: 'showAlert', context });
    }, replay ? 60000 : 4000);
    const result = replay ? 'replayResult' : cmd.path.endsWith('marker/add') ? 'markerResult' : null;
    confirmations.set(id, { context, timer, result });
  }
  applyCommand(mixState, cmd);
  renderAll();
}

function render(context, c) {
  const v = viewFor(c.action, c.settings, mixState);
  const shown = c.shown;
  if (v.title !== shown.title) toSd({ event: 'setTitle', context, payload: { title: v.title, target: 0 } });
  if (v.state !== shown.state) toSd({ event: 'setState', context, payload: { state: v.state } });
  const feedback = c.controller === 'Encoder' && v.feedback ? JSON.stringify(v.feedback) : '';
  if (feedback && feedback !== shown.feedback) toSd({ event: 'setFeedback', context, payload: v.feedback });
  c.shown = { title: v.title, state: v.state, feedback };
}

function renderAll() {
  for (const [context, c] of contexts) render(context, c);
  if (visiblePi && contexts.has(visiblePi)) sendLists(visiblePi, contexts.get(visiblePi), false);
}

function sendLists(context, c, always) {
  const lists = { ...listsFor(mixState), error: mixState ? '' : mixError, globals };
  const json = JSON.stringify(lists);
  if (!always && json === lastListsJson) return;
  lastListsJson = json;
  toSd({ event: 'sendToPropertyInspector', action: c.uuid, context, payload: lists });
}

function connectMix() {
  clearTimeout(retryTimer);
  resetPending();
  if (mix) {
    mix.removeAllListeners();
    mix.close();
  }
  const { host, port, pin } = globals;
  const ws = new WebSocketClient(`ws://${host}:${port}/ws?compact=1${pin ? `&pin=${encodeURIComponent(pin)}` : ''}`);
  mix = ws;
  ws.on('message', (text) => {
    let msg;
    try { msg = JSON.parse(text); } catch { return; }
    if (msg.type === 'state' && msg.state) {
      mixState = msg.state;
      reconcile(mixState);
      renderAll();
    } else if (confirmations.has(msg.id)) {
      const c = confirmations.get(msg.id);
      if (c.result && msg.type === 'ok') return;
      clearTimeout(c.timer);
      confirmations.delete(msg.id);
      const success = c.result ? msg.type === c.result && msg.ok : msg.type === 'ok';
      toSd({ event: success ? 'showOk' : 'showAlert', context: c.context });
    } else if (msg.type === 'auth_error') {
      ws.close('pin rejected');
    }
  });
  ws.on('close', (reason) => {
    if (mix !== ws) return;
    if (mixState || reason !== mixError) log(`disconnected from ${host}:${port} (${reason})`);
    resetPending();
    mixState = null;
    mixError = reason;
    renderAll();
    retryTimer = setTimeout(connectMix, RETRY_MS);
  });
}
