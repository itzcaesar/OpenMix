# Phone remote

OpenMix's **Phone / browser remote & WebSocket API** lets you mix from any phone
or tablet on your local network (off by default).

!!! warning
    While enabled, anyone on your network can control the mixer, so only turn it
    on at home or on a network you trust. **There is no password: the LAN is
    the trust boundary.** Cross-origin browser requests from other websites are
    refused, so an open tab cannot reach the mixer through `localhost`.

## Phone / browser UI and WebSocket API

Open **Settings > Phone Remote** (`TCP port 8080` unless you change it).
Settings displays your PC's live LAN link (`http://<LAN IP>:8080/`) with
**Copy link** and **QR / Open...** buttons, and clicking **Web** in the bottom
status bar opens the scannable QR code and URL switcher anytime.

The phone UI gives you tabs for:

- **Mixer:** live peak meters, tabular dB readouts, faders, input gain, mute,
  solo, per-strip processing FX toggles (`NR`, `Gate`, `EQ`, `Comp`, `DS`,
  `Duck`, `Rev`, `Lim`), and bus `Norm` / `Limit` toggles.
- **Sends & Pad:** per-bus send switches and levels, interactive 5-mode XY
  VoicePad (`Voice`, `Pan`, `Color`, `Space`, `3D 7.1`) for any strip or bus,
  and **Snapshots (`S1`–`S4`)** with selectable **Glide** automation (`Instant`,
  `0.25 s`, `0.5 s`, `1.0 s`, `2.0 s`, `4.0 s`).
- **Soundboard:** pages `A–D`, volume, and `Stop all`.
- **Scenes:** one-tap scene recall, plus a persistent bar for **Talk**, **Dim**,
  **Mono**, **Record**, and **Save Replay** over WebSocket (with HTTP polling
  fallback).

The same port exposes the HTTP/WebSocket API:

- `GET /api/state`: the mixer's state as JSON (strips + `fx` flags, buses,
  `VoicePad` state & `savedSnapshots`, soundboard, scenes, recording).
- `POST /api/command` with `{"path": "/openmix/strip/1/fader", "value": -6}`:
  execute one command.
- `ws://<this PC>:8080/ws`: send `{"path": ..., "value": ...}`, receive
  `{"type": "state", "state": {...}}` whenever the mix changes, plus
  `{"type": "ok"}` or `{"type": "error", ...}` for each command.

## Command paths

| Path | Value |
|---|---|
| `/openmix/strip/<n>/fader`, `/gain` | dB |
| `/openmix/strip/<n>/mute`, `/solo`, `/mono`, `/invert` | `0` or `1` |
| `/openmix/strip/<n>/fx/<nr\|gate\|eq\|comp\|deess\|duck\|rev\|lim>` | `0` or `1` |
| `/openmix/strip/<n>/send/<bus>` | `0` or `1` (bus name, e.g. `B1`) |
| `/openmix/strip/<n>/sendlevel/<bus>` | dB |
| `/openmix/strip/<n>/pad/mode`, `/x`, `/y`, `/reset` | mode `0..4`, `-1..1`, or `1` |
| `/openmix/strip/<n>/pad/save`, `/snapshot`, `/glide` | slot `1..4`, or seconds (`0..10`) |
| `/openmix/bus/<bus>/fader`, `/mute`, `/norm`, `/truepeak` | dB, or `0`/`1` |
| `/openmix/bus/<bus>/pad/<mode\|x\|y\|reset\|save\|snapshot\|glide>` | same as strip pad |
| `/openmix/monitor/dim`, `/mono`, `/alt` | `0` or `1` |
| `/openmix/talkback` | `1` talks, `0` stops |
| `/openmix/soundboard/<n>/play`, `/soundboard/stop`, `/soundboard/volume` | `1`, or dB |
| `/openmix/record`, `/replay/save`, `/scene/<n>` | `1`/`0`, or none |
