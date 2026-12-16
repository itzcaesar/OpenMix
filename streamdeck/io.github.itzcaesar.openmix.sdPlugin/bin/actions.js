'use strict';
// What each Stream Deck action sends to OpenMix and what its key shows, from OpenMix's state
// (the JSON in RemoteCommands.cpp, remoteStateJson). No I/O here, so it is tested on its own.

const FADER_MIN = -60;
const FADER_MAX = 12;
const PADS_PER_PAGE = 10;

const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const num = (v, fallback) => (Number.isFinite(Number(v)) && v !== '' && v !== null ? Number(v) : fallback);

// settings.target is "strip:<index>" or "bus:<name>", e.g. "strip:1", "bus:A1".
function findTarget(state, target) {
  if (!state || typeof target !== 'string') return null;
  const [kind, id] = target.split(':');
  if (kind === 'strip') {
    const s = (state.strips || []).find((x) => String(x.index) === id);
    return s ? { kind, id, name: s.name, faderDb: s.faderDb, mute: !!s.mute } : null;
  }
  if (kind === 'bus') {
    const b = (state.buses || []).find((x) => String(x.name).toLowerCase() === String(id).toLowerCase());
    return b ? { kind, id: b.name, name: b.displayName || b.name, faderDb: b.faderDb, mute: !!b.mute } : null;
  }
  return null;
}

const formatDb = (db) => (db <= FADER_MIN ? '-inf' : `${db > 0 ? '+' : ''}${db.toFixed(1)} dB`);

// The command for a key press (or a dial turn: input.ticks), or null when there is nothing to send.
function commandFor(action, settings = {}, state = null, input = {}) {
  switch (action) {
    case 'mute': {
      const t = findTarget(state, settings.target);
      return t && { path: `${t.kind}/${t.id}/mute`, value: t.mute ? 0 : 1 };
    }
    case 'fader': {
      const t = findTarget(state, settings.target);
      if (!t) return null;
      if (input.press)   // the dial pushed in or tapped: mute toggle
        return { path: `${t.kind}/${t.id}/mute`, value: t.mute ? 0 : 1 };
      const step = num(settings.step, 1);
      let db;
      if (input.ticks) db = t.faderDb + input.ticks * step;
      else if (settings.mode === 'nudge') db = t.faderDb + step;
      else db = num(settings.db, 0);
      return { path: `${t.kind}/${t.id}/fader`, value: clamp(Math.round(db * 10) / 10, FADER_MIN, FADER_MAX) };
    }
    case 'scene': {
      const n = Math.trunc(num(settings.scene, 0));
      return n >= 1 && (!state || n <= (state.scenes || []).length) ? { path: `scene/${n}`, value: 1 } : null;
    }
    case 'pad': {
      const n = Math.trunc(num(settings.pad, 0));
      if (n < 1) return null;
      return { path: `soundboard/${n}/${input.release ? 'release' : 'play'}`, value: 1 };
    }
    case 'record':
      return state ? { path: 'record', value: state.recording ? 0 : 1 } : null;
    case 'marker':
      return state?.recording ? { path: 'marker/add', value: 1 } : null;
    case 'replay':
      return { path: 'replay/save', value: 1 };
    case 'command': {
      const path = String(settings.path || '').trim();
      return path ? { path, value: num(settings.value, 1) } : null;
    }
    default:
      return null;
  }
}

// What a key shows: { title, state } with state 1 = lit, plus { feedback } for a dial's screen.
function viewFor(action, settings = {}, state = null) {
  if (!state) return { title: 'Offline', state: 0 };
  switch (action) {
    case 'mute': {
      const t = findTarget(state, settings.target);
      return t ? { title: t.name, state: t.mute ? 1 : 0 } : { title: 'Pick a\nchannel', state: 0 };
    }
    case 'fader': {
      const t = findTarget(state, settings.target);
      if (!t) return { title: 'Pick a\nchannel', state: 0, feedback: { title: 'OpenMix', value: '—', indicator: { value: 0 } } };
      const pct = Math.round(((t.faderDb - FADER_MIN) / (FADER_MAX - FADER_MIN)) * 100);
      return {
        title: `${t.name}\n${formatDb(t.faderDb)}`,
        state: t.mute ? 1 : 0,
        feedback: { title: t.mute ? `${t.name} (muted)` : t.name, value: formatDb(t.faderDb), indicator: { value: pct } },
      };
    }
    case 'scene': {
      const n = Math.trunc(num(settings.scene, 0));
      const name = (state.scenes || [])[n - 1];
      return name === undefined ? { title: 'Pick a\nscene', state: 0 } : { title: name, state: state.currentScene === n - 1 ? 1 : 0 };
    }
    case 'pad': {
      const n = Math.trunc(num(settings.pad, 0));
      const names = state.soundboardNames || [];
      if (n < 1 || n > names.length) return { title: 'Pick a\npad', state: 0 };
      return { title: names[n - 1] || padLabel(n - 1), state: (state.soundboardPlaying || [])[n - 1] ? 1 : 0 };
    }
    case 'record':
      return { title: state.recording ? 'REC' : 'Record', state: state.recording ? 1 : 0 };
    case 'marker':
      return { title: state.recording ? 'Mark ' + ((state.markerCount || 0) + 1) : 'Marker', state: 0 };
    case 'replay':
      return { title: 'Save\nreplay', state: 0 };
    case 'command':
      return { title: '', state: 0 };
    default:
      return { title: '', state: 0 };
  }
}

// Applies a sent fader, mute or record command to our copy of the state, so quick dial clicks and
// presses build on each other before OpenMix's next state arrives (which then replaces this copy).
function applyCommand(state, cmd) {
  if (!state || !cmd) return;
  if (cmd.path === 'record') { state.recording = cmd.value > 0.5; return; }
  const m = /^(strip|bus)\/([^/]+)\/(fader|mute)$/.exec(cmd.path);
  if (!m) return;
  const list = m[1] === 'strip' ? state.strips || [] : state.buses || [];
  const item = list.find((x) => String(m[1] === 'strip' ? x.index : x.name).toLowerCase() === m[2].toLowerCase());
  if (!item) return;
  if (m[3] === 'fader') item.faderDb = cmd.value;
  else item.mute = cmd.value > 0.5;
}

const padLabel = (p) => `${'ABCDEFGH'[Math.floor(p / PADS_PER_PAGE)] || '?'}${(p % PADS_PER_PAGE) + 1}`;

// Choices for the property inspector's drop-downs.
function listsFor(state) {
  if (!state) return { connected: false, targets: [], scenes: [], pads: [] };
  return {
    connected: true,
    targets: [
      ...(state.strips || []).map((s) => ({ value: `strip:${s.index}`, label: `Input ${s.index} · ${s.name}` })),
      ...(state.buses || []).map((b) => ({ value: `bus:${b.name}`, label: `${b.name} · ${b.displayName || b.name}` })),
    ],
    scenes: (state.scenes || []).map((name, i) => ({ value: i + 1, label: `${i + 1} · ${name}` })),
    pads: (state.soundboardNames || []).map((name, i) => ({ value: i + 1, label: `${padLabel(i)}${name ? ` · ${name}` : ''}` })),
  };
}

module.exports = { commandFor, viewFor, listsFor, applyCommand, findTarget, formatDb };
