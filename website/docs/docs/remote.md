# Phone remote

OpenMix's **Phone / browser remote & WebSocket API** lets you mix from any phone
or tablet on your local network (off by default).

!!! warning
    Enable **Require pairing PIN** in **Settings > Remote & Integrations** on shared Wi-Fi
    networks: OpenMix embeds `?pin=<6-digit PIN>` into the QR code so your phone
    pairs in one scan while unauthorized HTTP/WebSocket clients receive `401
    Unauthorized` (repeated wrong PIN attempts from the same IP are temporarily
    rate-limited with `429 Too Many Requests`, and rotating the PIN disconnects
    existing WebSocket sessions immediately). Cross-origin browser requests from
    other websites are always refused, so an open tab cannot reach the mixer
    through `localhost`.

!!! tip "Phone can't open the link?"
    Windows Firewall blocks it on networks marked **Public**. The installer adds an
    `OpenMix Remote` allow rule for **Private and Domain** networks; on older
    installs click **Phone can't connect? Allow through firewall** in the QR popup
    (Windows asks for admin once). Keep trusted home Wi-Fi set to **Private** in
    Windows Settings, and check the phone is on the same network as the PC: guest
    Wi-Fi and phone VPNs keep them apart.

## Phone / browser UI and WebSocket API

Open **Settings > Remote & Integrations** (`TCP port 8080` unless you change it).
Settings displays your PC's live LAN link (`http://<LAN IP>:8080/`, including
`?pin=...` when PIN auth is enabled) with **Copy link**, **QR / Open...**, and
**Regenerate PIN** buttons, and clicking **Web** in the bottom status bar opens
the scannable QR code and URL switcher anytime.

Phone Remote 2.0 adapts automatically to 1-column phones and 2-column tablets/landscape:

- **Header & Transport:** live connection indicator, engine **CPU%** readout,
  PIN lock dialog, and **Talkback** (tap to talk, tap again to stop), **Dim**,
  **Mono**, **Alt spk**, **Record**, and **Save replay** keys.
- **Mixer:** each channel ends in its coloured name plate like the desk, a level
  meter, tabular dB readouts (tap a readout to reset to `0.0 dB`), `-`/`+` fine
  nudge buttons, faders, mute, solo, mono, polarity invert, a collapsible strip FX drawer with input gain and the
  10 keys (`HPF`, `LPF`, `NR`, `Gate`, `EQ`, `Comp`, `DS`, `Duck`, `Rev`, `Lim`),
  and bus `EQ`, `Comp`, `Norm`, and `TP` (`-1 dBTP`) keys. The phone follows
  [built-in control visibility](strips.md#built-in-controls) on the desk.
  When a channel hides controls, its state includes their names in `hiddenFx`.
  Remote commands can still adjust those effects.
- **Sends & Pad:** per-bus send switches and dB sliders, interactive 5-mode XY
  VoicePad (`Voice`, `Pan`, `Color`, `Space`, `3D 7.1` with virtual 7.1 speaker
  ring, corner labels and live coordinate readout) for any strip or bus, plus
  **Snapshots (`S1`-`S4`)** with **Save** / **Clear** arming and **Glide**
  timing (`Instant`-`4 s`).
- **Soundboard:** pages `A-D` (10 pads per page), pad accent colour bars,
  effective duration and modifier badges (`Loop`, `1.5x`, `+3.0st`, `Rev`,
  `Hold` with real press-and-hold touch release), live playback progress bars,
  volume, and `Stop all`.
- **Media:** active track artwork (`GET /api/media/art`), title/artist, live scrub
  slider, shuffle/prev/play-pause/next/repeat controls, **DMCA Safe** toggle,
  volume slider, playlist switcher, tap-to-play track list, and colour-coded
  **Section** cue buttons to jump straight to song sections.
- **Scenes:** one-tap recall, with the active scene highlighted.

The same port exposes the HTTP/WebSocket API. When PIN auth is enabled, call
`POST /api/auth` with `{"pin":"<PIN>"}` to receive a short-lived session token
and pass `X-OpenMix-Token: <token>`, `Authorization: Bearer <token>`, or
`?token=<token>` (the phone page strips `?pin=` from the URL and keeps only the
session token in `sessionStorage`). Legacy `X-OpenMix-Pin: <PIN>` and `?pin=<PIN>`
remain supported for Stream Deck and existing scripts.

- `POST /api/auth`: exchange a pairing PIN for a 12-hour session token
  (`{"token": "...", "authRequired": true, "expiresInSec": 43200}`). Tokens are
  invalidated immediately when the PIN changes.

- `GET /api/state`: the mixer's state as JSON (strips + `colour`, `rmsDb`, `fx`
  flags, buses + `isVirtual`, `eqOn`, `compOn`, `VoicePad` state &
  `savedSnapshots`, soundboard modes/progress, `media` playback/playlists/sections,
  `currentScene`, `cpuPercent`, recording).
- `GET /api/media/art`: PNG album/video artwork for the active Media Player track.
- `POST /api/command` with `{"path": "/openmix/strip/1/fader", "value": -6}`:
  execute one command.
- `ws://<this PC>:8080/ws`: send `{"path": ..., "value": ...}`, receive
  `{"type": "state", "state": {...}}` whenever the mix changes, plus
  `{"type": "ok"}` or `{"type": "error", ...}` for each command.

For WebSocket clients, add a positive integer `id` to a command to match
the response to the request. For `replay/save`, `ok` acknowledges the
request. Wait for `replayResult` with the same ID and check `ok` and `error`
to learn whether the files were saved.

Clients using `/ws?compact=1` receive a full initial state. Preserve the
previous track names and durations when a later message omits them. Use the new full state on reconnect. The default WebSocket and HTTP state include them.

## Locked controls

The remote follows [individual control locks](interface.md#lock-individual-controls)
on each channel. The server rejects commands for locked controls, even if
the remote has an older view of the desk. Other controls remain usable.
The `controlLocks` bitmask uses 1 for fader, 2 for mute, 4 for routing,
8 for processing, 16 for device assignment, 32 for strip gain and 64 for
solo and solo-safe. A strip with `locked` set also blocks every strip command.

## Command paths

| Path | Value |
|---|---|
| `/openmix/strip/<n>/fader`, `/gain` | dB |
| `/openmix/strip/<n>/mute`, `/solo`, `/mono`, `/invert` | `0` or `1` |
| `/openmix/strip/<n>/fx/<hpf\|lpf\|nr\|gate\|eq\|comp\|deess\|duck\|rev\|lim>` | `0` or `1` |
| `/openmix/strip/<n>/pan`, `/panl`, `/panr` | `-1..1` (Balance X or Dual L/R endpoints) |
| `/openmix/strip/<n>/panmode`, `/panlaw` | mode `0` (Balance) / `1` (Dual), law `0` (`-3 dB`) / `1` (`-4.5 dB`) / `2` (`-6 dB`) |
| `/openmix/strip/<n>/send/<bus>` | `0` or `1` (bus name, e.g. `B1`). [Protected sends](buses.md#routing-protection) reject send, level and pan commands. The send's `blockedBy` field names the protected bus slot or is empty. |
| `/openmix/strip/<n>/sendlevel/<bus>` | dB |
| `/openmix/strip/<n>/sendpan/<bus>` | `-1..1` |
| `/openmix/strip/<n>/pad/mode`, `/x`, `/y`, `/reset` | mode `0..4`, `-1..1`, or `1` |
| `/openmix/strip/<n>/pad/save`, `/clear`, `/snapshot`, `/glide` | slot `1..4`, or seconds (`0..10`) |
| `/openmix/bus/<bus>/fader`, `/mute`, `/fx/eq`, `/fx/comp`, `/norm`, `/truepeak` | dB, or `0`/`1` |
| `/openmix/bus/<bus>/pan`, `/panl`, `/panr`, `/panmode`, `/panlaw` | same as strip pan |
| `/openmix/bus/<bus>/pad/<mode\|x\|y\|reset\|save\|clear\|snapshot\|glide>` | same as strip pad |
| `/openmix/monitor/dim`, `/mono`, `/alt` | `0` or `1` |
| `/openmix/talkback` | `1` talks, `0` stops |
| `/openmix/soundboard/<n>/play`, `/release`, `/soundboard/stop`, `/soundboard/volume` | `1`, or dB |
| `/openmix/media/<playpause\|play\|pause\|stop\|next\|prev>` | `1` |
| `/openmix/media/seek`, `/volume`, `/mute`, `/dmca`, `/shuffle`, `/repeat` | seconds, dB, `0`/`1`, or `0..2` |
| `/openmix/media/playlist`, `/track`, `/section` | playlist/track/section index (`0..`) |
| `/openmix/marker/add` | `1` during a recording. State includes `markerCount` and WebSocket callers receive `markerResult`. |
| `/openmix/record`, `/replay/save`, `/scene/<n>` | `1`/`0`, or none |

## Stream Deck

The OpenMix plugin for Elgato Stream Deck (Stream Deck 6.5 or later, Windows) talks to the
WebSocket above, so it needs **Phone / Browser Remote** switched on in OpenMix.

1. Download `OpenMix.streamDeckPlugin` from the
   [latest release](https://github.com/itzcaesar/OpenMix/releases/latest) and double-click it.
2. Drag an OpenMix action onto a key. In its settings, open **OpenMix** at the bottom: the
   defaults (`127.0.0.1`, port `8080`) work when OpenMix runs on the same PC. Type the PIN if
   OpenMix asks for one, and use the PC's LAN address to control OpenMix on another computer.
3. Pick the channel, scene or pad from the lists, which fill in once OpenMix is connected.

| Action | What it does |
|---|---|
| **Mute** | Mutes or unmutes an input or a bus; the key lights while muted. |
| **Fader** | On a key, sets a level or moves it by a step. On a Stream Deck + dial, each click moves it by the step, a press mutes, and the screen shows the level. |
| **Scene** | Recalls a scene; the key lights while that scene is active. |
| **Soundboard pad** | Plays a pad; the key lights while it plays, and Hold pads play while the key is held. |
| **Add recording marker** | Adds a numbered marker to the current take. |
| **Record** / **Save replay** | Start or stop recording, or save the replay buffer. |
| **Remote command** | Sends any path from the table above, e.g. `media/playpause` or `monitor/dim` with `1`. |

Keys read **Offline** while the plugin can't reach OpenMix, and a press on them shakes instead
of sending. The plugin's source is in `streamdeck/` in the repository.
