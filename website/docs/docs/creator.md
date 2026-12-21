# Scenes, hotkeys & creator tools

## Scenes

A scene is a saved mix: strip and bus levels, mutes, solos, sends (on,
level, pre-fader), processing settings, plugin bypass and wet/dry, the
voice pad, bus EQ and compressor, and the soundboard's level and buses.
Sources, devices and the plugins themselves are not part of a scene, so
switching is instant, and every level glides to its new value without a
click.

The scene stepper in the header switches scenes: **<** and **>** step
through them, the picker lists them, **Store** saves the current mix into
the selected scene and **New** saves it as a new one. The picker's menu
also renames or deletes scenes and opens Hotkeys. Deleting a scene moves the
hotkeys of later scenes up with them. Scenes are saved with
the session. On the phone remote, `/openmix/scene/<n>` switches to scene n
(counting from 1).

**Fade time** in the Scene menu (off, 0.5, 1, 2 or 5 s) makes faders and
send levels glide from where they are to the scene's levels, like moving
faders. Mutes, routing and processing still switch at once.

**Auto-switch scene for active app/game** in the Scene menu lets you bind a
scene to any running `.exe` (for example `cs2.exe` or `Spotify.exe`). While
auto-switching is enabled, bringing that game or app into the foreground
automatically recalls its bound scene.

**Portable Rig Bundles (`.openmix`)** under **Mixer > Export / Import rig
bundle (.openmix)...** (and **Settings > General**) package `session.xml`,
scenes (including `autoAppExe` bindings), strip presets, global hotkeys, and
optional soundboard & media player files (up to 64 MB per file) into one ZIP
archive; importing on another PC automatically extracts missing audio/video
clips into `%APPDATA%\OpenMix\ImportedPads` and `%APPDATA%\OpenMix\ImportedMedia`.

## Global hotkeys

**Settings > General > Hotkeys...** (or **Setup > Hotkeys...**, or **Hotkeys...**
in the Scene menu). These work
in any app, also while a game is in front, and the keys still reach that
app, so pick combinations it doesn't use (for example with Ctrl+Alt).

- **+ Add hotkey**, pick what it does, then press the keys (Escape
  cancels). Click a hotkey's keys to change them; **Remove** deletes it.
  A combination can only be used once.
- An **!** beside the keys warns of a possible conflict. Hover over the
  button to see the reason. OpenMix checks loaded bindings, mixer shortcuts
  and Windows reservations when the list opens or changes. Windows can also
  report a shortcut registered by another app. This check cannot detect every
  key an app listens for. If two actions fire, choose a different combination.
- Actions: mute or unmute a strip, **push to talk** on a strip (open while
  you hold the keys, muted when you let go), recall a Voice Pad snapshot
  (`S1`–`S4`) on any strip or bus, play a soundboard pad, stop
  all sounds, **media player** controls (play/pause, next track, previous track,
  toggle DMCA Safe), start or stop recording, save the replay, switch to a scene,
  **talkback** (while you hold the keys), **dim** the monitor bus, or create a
  **Macro** (multi-action) hotkey chaining several steps onto one shortcut.
- Keys sent by other software (macro tools, remote desktop) are ignored
  on purpose.

!!! note
    Global hotkeys use a keyboard hook that only listens. A game with
    strict anti-cheat could in principle object to any keyboard hook;
    Discord and OBS use the same mechanism. The hook runs on its own
    thread, so a busy OpenMix never slows typing in other apps.

## Recording and replay

- **Record** (Ctrl+Shift+R) writes every bus, every strip, or both, to
  one **16-bit**, **24-bit** (default) or **32-bit IEEE float** WAV file—or
  lossless **16/24-bit FLAC**—each in
  `Documents\OpenMix Recordings\<date and time>` (or a custom folder set in
  **Settings > Audio & Recording**; a second take in the same second gets its
  own folder). Long WAV recordings automatically roll over to `_part2.wav`,
  `_part3.wav`, etc. at `~3.8 GB` before the 4 GB RIFF boundary, and OpenMix
  warns below `1 GB` free disk space and stops cleanly below `128 MB`.
  While recording, the button shows the elapsed time. Changing the sample
  rate in Audio settings stops the recording, so the files never play back
  at the wrong speed.
- The dots next to Record (and **Settings > Audio & Recording**) choose what to
  record, pick **WAV** or **FLAC** and the bit depth, set the **replay buffer**,
  and choose or open the recordings folder.
- **Replay buffer** keeps recent audio from the selected bus. For separate files,
  turn on **Multi-track replay stems** in the Record menu. This adds the local
  Mix, active strips and active buses. Multi-track history is limited to 120
  seconds. Restarting audio keeps the selection and begins a fresh history.
  At 48 kHz, a minute of replay uses about 22 MiB per stereo track. Shorten
  the history or turn replay off to free memory. A save already in progress
  keeps its audio until the export finishes.
- Press **Replay** (Ctrl+Shift+S) to save in the background. Bus and strip
  numbers keep filenames distinct even when two names match. An incomplete
  export reports the failed files and leaves the successful files in place.
  A recording warning about dropped frames means the affected files may
  contain gaps. Check the take before using it.
- **Best practices:** Record **both** strips and buses in **24-bit** or
  **32-bit float** WAV when you want isolated stems (processed mic, game,
  music) alongside the live bus mixes, and lock all Windows/OpenMix devices to
  `48000 Hz` beforehand so you never have to change sample rates mid-session.

!!! warning "What DMCA Safe covers"
    Enable **DMCA Safe** before starting protected media. Selected hardware
    outputs still play that media. It skips bus EQ, compression and inserts
    and follows the local output level, mute and safety limiter. OpenMix keeps
    it out of virtual buses, chained bus feeds, bus recordings and bus replays.
    Soundboard browser previews also stay on the local monitor.

    The separate **Mix** stem includes media even with DMCA Safe enabled.
    For a stream or VOD, use the intended bus file. Avoid capturing the
    headphone output through desktop capture, a virtual cable or an external
    loopback. Check your destination before going live.

### Recording markers

While recording, press **Ctrl+Shift+M** to mark the current point. To name it,
type in **Optional label** in the Recorder and press Enter or click **Mark**.
Leave the label blank for a numbered marker. You can also assign a global
hotkey or use **Add marker** on the phone or **Add recording marker** on Stream Deck.

Open the take folder to find `Markers.txt`. Import it as a label track in your
editor. Each line contains the same start and end time in seconds followed by
the label, separated by tabs. The time comes from the audio frames recorded.
When a WAV splits, import `Markers_part2.txt` with the second part, and so on.
Times restart at zero for each part and marker numbers continue across the take.

## Soundboard

A tab of the right sidebar (the header's **Sidebar** button or `Ctrl+B` shows
or hides it).

![The Soundboard: page A with ten named pads showing their length, mode and key (Applause playing), a level meter, the volume slider, the buses it plays on (Phones, Stream, Call), Browse and Stop all.](../assets/soundboard.png){ .desk-shot width="300" height="524" loading=lazy }

- 40 pads for WAV, MP3, FLAC, Ogg, AIFF or Windows Media Foundation audio
  (M4A, AAC, etc.) up to 60 seconds, in four pages (**A**–**D**) of 10. Click a
  pad, or press `1–9` and `0` anywhere in OpenMix, to play the page shown. Pads
  fire as soon as you press. A page key shows a dot while one of its pads plays on
  another page.
- Click **Browse...** on the soundboard, use the embedded **Soundboard Browser**
  panel right inside the sidebar (with a **Pop out** button to open it larger),
  or right-click a pad > **Browse Myinstants...**:
    - Search across **Myinstants**, **Wikimedia Commons**, **Openverse (CC)**,
      and the **Local** cache, paste a direct audio or web page URL, or load an
      audio file straight from disk via **Local file...**.
    - See all 10 slots on Pages **A**–**D** at a glance in the **Target Pad &
      Page** dock: click any tile to target/replace it (or keep **Auto next
      empty** lit), double-click a tile to audition it, or click **Fill N empty**
      with live progress and **Cancel** support.
    - Preview sounds before loading them into a pad (`Space` or double-click a
      result row previews; `Enter` loads onto the target pad; previews play only
      to your hardware monitor bus—or the first active, unmuted hardware bus
      `A1`–`A4`—never into virtual `B` buses).
- Drop audio files on a pad to load it (several files fill the following
  pads), or anywhere on the soundboard to fill the page's empty pads.
- Right-click a pad (or `M`) to load, rename, clear, open **Edit sound (trim,
  speed, pitch)...** (interactive waveform view with draggable `IN`/`OUT` trim
  handles, `0–2000 ms` fade-in/out ramps, **Normalize** (`-0.5 dBFS`), independent
  **Pitch** (`-12..+12 st`) and **Speed** (`0.25–2.0x`), **Reverse**, up to 16
  draggable per-waveform **Sections** (drag edges to resize or drag body to move)
  with custom speed/pitch curves, mode selector,
  per-pad **Play on** bus override, and per-pad **Duck strips** target/depth),
  or set its:
    - **Volume** (before the soundboard volume);
    - **Mode:** *Play once* (press again to stop, with a short fade),
      *Restart* (press again to start over), *Loop* (seamless 15 ms boundary
      crossfade until pressed again) or *Hold to play* (plays while the pad,
      its key or its hotkey is held);
    - **Colour** (the bar along the bottom of the pad);
    - **Play on (override)** and **Duck strips while playing** (to dip music or a
      mic automatically while a sound plays).
- While a pad plays, its bottom bar shows how far it has got.
- Its own volume and meter, and **Play on** keys for the buses it plays on
  (A1 and B1 by default, so you and your stream both hear it).
  **Stop all** stops every pad.

## Media Player & Cinema

Switch the right sidebar tab to **Media Player** for an embedded audio/video
deck and playlist manager routed straight into OpenMix's buses (while a compact
**Mini Now Playing** bar stays visible at the bottom of the Soundboard tab):

- **Formats & video playback:** Drop files, folders, or M3U/M3U8 playlists (or
  click **+ Add**) for `WAV`, `FLAC`, `MP3`, `Ogg`, `AIFF`, `M4A`, `AAC`, `WMA`,
  `MP4`, `M4V`, `MOV`, `MKV`, `AVI`, `WMV`, and `WEBM`. Video streams use hardware-accelerated
  Windows Media Foundation decoding with automatic portrait rotation (`90°/180°/270°`),
  5.1/7.1 surround downmix, A/V output latency compensation, an interactive
  `16:9`-capable sidebar stage (click to play/pause, double-click for **Cinema**),
  and a resizable pop-out **Cinema** fullscreen video window.
- **Playlists & Queue (Up Next):** Filter views (`All Media`, `Favorites`,
  `Videos Only`), custom named playlists with M3U/M3U8 import & export, live
  search filter, manual **Queue**, inline **Rename title / artist**, and
  drag-to-reorder rows inside custom playlists and the Queue. Dragging a track
  row over the **Soundboard** tab header and dropping onto a pad automatically
  slices and loads it onto that pad.
- **Mixing & Broadcast Tools:** Equal-power DJ **Xfade** (`Off / 2s / 3s / 5s`),
  **Auto-LUFS** (`-14 LUFS` loudness normalization), **DMCA Safe** (see
  [Recording and replay](#recording-and-replay) for the Mix stem exception), per-bus **Play on** sends, and **Duck under** strip sidechain ducking
  with selectable depth (`-6 / -12 / -18 / -24 dB`).
- **Media Editor (`Trim`):** Non-destructive zoomable waveform editor with
  video scrubbing, zero-crossing **Snap 0**, draggable `IN` / `OUT` handles
  (or `I` / `O` keys), `Left/Right` step scrub, `fadeIn` / `fadeOut` curve
  shapes (`S-Curve`, `Linear`, `Equal-Power`), independent WSOLA **Pitch**
  (`±12 st`) and **Speed** (`0.25–2.0x` or **Varispeed** lock), **A–B Loop**
  markers (`Set A`, `Set B`, `Clr A-B`), colour-coded **Sections** (with
  per-section speed, pitch, gain, `Auto-Skip`, `Loop`, click-to-jump pills, and
  **Split Sections**), and **To Soundboard...** one-click slice export.
