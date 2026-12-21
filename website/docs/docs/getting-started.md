# Getting started

## Requirements

- 64-bit Windows 10 (2004 or later) or Windows 11.
- For source builds, install Visual Studio 2026 with **Desktop development
  with C++** (includes CMake) and the stable Rust toolchain for DeepFilterNet.

## Install

Choose a download on the [latest release page](https://github.com/itzcaesar/OpenMix/releases/latest).

- **Installer.** Run `OpenMix-1.0.13-setup.exe` for a standard installation. The installer can also register `OpenMixASIO.dll` for use in a DAW.
- **Portable app.** Extract `OpenMix-windows-x64.zip` into a folder and run `OpenMix.exe`. Keep the DLLs in the same folder.
- **Stream Deck plugin.** If you use a Stream Deck, open `OpenMix.streamDeckPlugin` with the Stream Deck app.

The Windows build is unsigned. SmartScreen may show a warning.
To verify a download, open PowerShell in the download folder and run
`Get-FileHash .\OpenMix-1.0.13-setup.exe -Algorithm SHA256`.
For a different package, substitute its filename. Compare the result with
the matching entry in `SHA256SUMS.txt` on the release page. If the hashes
differ, discard the file.

Open **Settings > Updates & About** to check for future releases.

## Build it yourself

Clone with submodules (JUCE and RNNoise):

```powershell
git clone --recursive https://github.com/itzcaesar/OpenMix.git
```

**In Visual Studio:** File > Open > Folder, pick the `vs2026` preset, set
the startup item to `OpenMix.exe`, press F5.

**From a Developer PowerShell for VS 2026:**

```powershell
cmake --preset vs2026
cmake --build --preset release
ctest --test-dir build -C Release
.\build\OpenMix_artefacts\Release\OpenMix.exe
```

## The window

- **Header:** OpenMix, the **Mixer**, **View** and **Setup** menus, the
  scene stepper (**<**, the scene picker, **>**, **Store**, **New**),
  **Record** and its options, **Replay**, **Sidebar** (`Ctrl+B`, shows or hides
  the tabbed Soundboard + Media Player sidebar), and the window buttons. Drag the header to move the
  window; double-click it to maximise. **Settings** is in the Setup menu.
- **Inputs** on the left, **buses** on the right. **+ Strip** and **+ Bus**
  sit next to the section names. Buses are grouped **Hardware** (A1 to A4)
  and **Virtual** (B1 to B4, up to 8 buses total); **+ Bus** asks for the
  group first, then an optional custom name, and takes the next free slot in
  that group.
- Every strip and bus anchors its bottom keys, latency readout and coloured
  name plate along the same line across the desk, while section headers click to
  collapse or expand (**Alt+click** toggles all columns). The number above each
  meter is the held peak; a red bar under it marks 0 dBFS or more.
- The **bottom bar** shows `LIVE` / `OFFLINE`, the engine's own CPU%, plugin
  scanning, recording and `LOCKED` badges, a clickable `Web` chip when Phone
  Remote is enabled, and on the right the audio device capsule (driver, sample
  rate, buffer/latency and dropouts). Click the device name to open Audio settings.

## Choose an audio device

On first launch, a 3-step **Setup Wizard** guides you through selecting your
microphone and headphones/speakers (with a live input meter), checking for
virtual cables to feed Discord or OBS (with optional auto-routing to **B1**),
and running a 3-second noise-floor calibration that suggests **Gate** and
**RNNoise** defaults. Reopen it anytime from **Setup > Setup wizard...**.

You can also click **Choose audio device** at the bottom right or click
**Audio settings** in the notification. Select a driver, then choose your
headphones, speakers or audio interface under **Output**. The button stays
highlighted until a device opens. You can reopen this panel from
**Setup > Audio device**.

![The Audio settings notification above the highlighted Choose audio device button.](../assets/device-setup.png){ .desk-shot width="700" height="126" }

If you use a separate USB microphone, leave **Input** at **`<none>`**.
On **Input 1**, choose **Windows input device** and select your microphone.
For an ASIO interface, choose **Main device** on the strip and pick the
channel your microphone uses.

OpenMix remembers your selection between sessions. Switching drivers clears
the input and output choices. If the saved device disappears, OpenMix stays
offline. Reconnect it and press **Ctrl+R** to restart audio, or click
**Choose audio device** to select another device.

If an audio change fails, click **Restore previous** to reopen your last
working setup. To check the signal from a microphone or app to its outputs,
click **CPU** in the bottom bar and open **Signal paths**.

## First mix

See [Quick start](index.md#quick-start-mic-to-discord-music-to-your-headphones)
on the home page: mic on Input 1, an app on Input 2, A1 to your headphones,
B1 to a virtual cable for Discord or OBS. For how many cables you need and
complete setups (calls, streaming with OBS, podcasts), see
[Setups & best practices](setups.md).

## Windows and audio setup

### Do you need ASIO?

- **For virtual mixing: no.** If you are mixing apps, games, Discord, a USB
  mic, a gaming headset or virtual cables, **Windows Audio (WASAPI)** is all
  you need—and usually easier, because shared-mode WASAPI lets Windows and
  OpenMix share your headphones without exclusive-lock conflicts. Avoid
  wrapper drivers like `ASIO4ALL` unless you specifically need them, as they
  often lock out Discord or browsers.
- **Use ASIO** if you own a studio audio interface with native
  manufacturer ASIO drivers (Focusrite, Behringer UMC, Audient, RME, SSL,
  etc.) and want the lowest possible latency (`64–128` samples) for live mic
  monitoring with one shared hardware clock. Pick **ASIO** and your interface
  as Output in **Setup > Audio device**, then choose the mic on its strip
  under **Main device** (not **Windows input device**), the same job as
  VoiceMeeter's ASIO patch.
- **Separate mic and headphones on Windows Audio:** If your mic (e.g. USB
  mic) and headphones are two different Windows devices, set Output to your
  headphones and Input to **`<none>`** in **Setup > Audio device**, then
  pick your mic on Strip 1 with **Windows input device** so OpenMix's clock
  bridge prevents split-clock crackling.

### Windows Playback and Recording best practices

Open Windows' classic Sound panel (`Win + R`, run `mmsys.cpl`) and apply
these settings across your **Playback** and **Recording** devices:

- **Default Playback device (choose one workflow):**
  - *Zero-cable whole-desktop capture (`All desktop audio (except OpenMix)`):*
    Leave Windows Default Playback on your real headphones/speakers and pick
    **Application audio > All desktop audio (except OpenMix - no cable needed)**
    on a strip (or on the pinned **Virtual Cable** strip) to capture every
    desktop app without feedback or third-party virtual cables.
  - *Per-app capture (`Application audio`):* Leave Windows Default Playback on
    your real headphones/speakers. Use **Isolate app's own output** in a captured
    strip's source menu to move that app's direct sound onto an unused device.
    OpenMix picks a free virtual cable when available. If you see
    [APP 2X](setups.md#hear-apps-only-through-openmix), hover over the input
    to see which app and bus share a Windows playback device.
  - *Whole-desktop capture via virtual cable (`Virtual Cable`, until EV signing):*
    Set Windows Default Playback to a virtual cable (`CABLE Input`), then pick
    that cable on OpenMix's pinned **Virtual Cable** strip (under **Virtual
    cable playback loopback** or **Virtual cable capture**) and route it to
    `A1` (headphones) and your other buses. This strip is a workaround until
    OpenMix can afford EV driver signing for [Phase 7](roadmap.md); if you also
    output `B1` to a virtual mic for Discord/OBS, use a second virtual cable (or
    an unused physical output for Virtual Cable) so `B1` does not feed back into
    the same cable.
  - *Whole-desktop capture via spare physical output (`Windows output (loopback)`):*
    Set Windows Default Playback to an unused/dummy device (such as monitor HDMI
    audio), capture that device on a strip via **Windows output (loopback)**,
    and send it to `A1` (your real headphones). All Windows audio flows through
    OpenMix with no feedback.
- **Default Recording / Discord & OBS mic:** Point bus `B1` at a virtual
  cable's playback end (`CABLE Input`) and pick `CABLE Output` as the mic in
  Discord or OBS (or set `CABLE Output` as Windows Default Recording / Default
  Communications so games default to your mixed mic).
- **Lock everything to `48000 Hz`:** In *Properties > Advanced* on your
  headphones, mic and virtual cables, set **`24-bit, 48000 Hz`** (or
  `16-bit, 48000 Hz` if that is the device's maximum). OpenMix, OBS and
  Discord all run at `48 kHz` natively, so matching avoids extra resampling.
- **Turn OFF Exclusive Mode:** Uncheck *Allow applications to take exclusive
  control of this device* in *Properties > Advanced* on shared headphones,
  mics and virtual cables so games or browsers cannot steal the device mid-mix.
- **Turn OFF Audio Enhancements and Spatial Sound** on devices OpenMix reads
  or writes so Windows does not add hidden EQ, virtual surround or phase
  issues.
- **Disable Communications auto-ducking:** On the **Communications** tab of
  `mmsys.cpl`, choose **Do nothing** so Windows does not lower music/game
  volumes whenever a call starts.
- **Keep "Listen to this device" OFF** on mics and `CABLE Output`—OpenMix
  monitors via your `MON` bus (`A1`), and Windows' listen checkbox creates
  echo or feedback.
- **Avoid double mic processing:** If OpenMix is running NR, Gate, Comp or
  De-esser on your mic, turn off Windows AGC/Noise Suppression and Discord's
  Krisp/AGC so two processors don't pump against each other.
- **WASAPI buffer and USB stability:** `256–480` samples (Windows shared
  WASAPI's engine period is `10 ms` / `480` samples at `48 kHz`) is a reliable
  sweet spot; plug USB mics/headsets directly into motherboard USB ports
  rather than unpowered hubs.

## Settings

Open **Setup > Settings** and type a few words in **Search settings**.
Try "instant replay" or "meter peak". Click a result or press **Enter** for the
first match. OpenMix highlights the section and scrolls it into view.
Press **Esc** in the search box to return to the six tabs.

![A search for instant replay highlights the replay buffer in Audio & Recording.](../assets/search.png){ .desk-shot width="900" height="660" loading=lazy }

### Settings tabs

![The Console & UI tab shows colour theme, font and smoothing, soundboard in the sidebar, meter peak hold, scene crossfade time, solo mode and monitor dim.](../assets/settings.png){ .desk-shot width="900" height="660" loading=lazy }

- **General:** startup with Windows, start minimized, close to system tray,
  destructive action confirmations, quick buttons for **Hotkeys...** and
  **Routing matrix...**, session import/export/reset, and **Portable Rig Bundle
  (`.openmix`)** export/import (packs `session.xml`, global hotkeys, strip
  presets, scenes, soundboard pad audio and media tracks (up to 64 MB per file)
  into one archive for moving between PCs). In the tray, double-click opens the mixer; right-click quits.
- **Console & UI:** dark/light theme, always on top, lock
  controls, embedded **Inter / JetBrains Mono** vs **System** font family,
  Direct2D **Smooth AA** vs **Grid-fitted** text rendering, and meter peak-hold
  ballistics (*Off*, *Standard 1.5 s*, *Long 4 s*, *Infinite*).
- **Audio & Recording:** live audio device summary card (with `WASAPI Shared`,
  `WASAPI Low-Lat`, `WASAPI Excl`, `DirectSound` and `ASIO` driver modes),
  **Low-latency secondary WASAPI & wireless/USB bridge** (`IAudioClient3` +
  tight `~3.3–5 ms` `ClockBridge` headroom), one-click **OpenMixASIO.dll**
  virtual ASIO driver registration/unregistration, auto-restart engine,
  optional 10-second digital-silence input warning (off by default), multitrack recording target, **WAV**
  (`16/24-bit` PCM or `32-bit float`, auto-split at `~3.8 GB`) or lossless
  **FLAC** (`16/24-bit`) format with `1 GB` / `128 MB` free-disk protection,
  custom recordings folder, and replay buffer length/bus.
- **Plugins:** custom VST3/VST plugin scan locations (add via folder picker,
  paste path, or drag-and-drop), background rescan, crash-safe process probing,
  optional out-of-process audio worker isolation, skipped-plugin retry, and
  presets folder.
- **Remote & Integrations:** phone / browser remote & WebSocket API over LAN, optional
  **6-digit Pairing PIN** protection (auto-embedded in the QR code URL), live
  URL link and QR code.
- **Updates & About:** automatic startup/periodic GitHub release checks, manual
  **Check for updates**, one-click in-app installer/portable updater, and quick
  access to the log folder.

## Where things are saved

| What | Where |
|---|---|
| Audio health events | `%APPDATA%\OpenMix\audio-events.xml` (up to 100 events for seven days). Use **Audio health > Events > Clear history** to remove the file. |
| Session (devices, theme, strips, collapsed sections, plugins and their settings, buses, soundboard, media player) | `%APPDATA%\OpenMix\session.xml`, every 10 seconds (plugin state at most once a minute) and on exit |
| Working sessions | Up to five clean exits with audio running in `%APPDATA%\OpenMix\History\Working` |
| Timed autosaves | Up to 20 copies in `%APPDATA%\OpenMix\History` |
| Scenes | inside the session |
| App settings (startup, tray, UI/fonts, phone/WebSocket, hotkeys, recording options) | `%APPDATA%\OpenMix\settings.xml` |
| Soundboard & media peak caches | `%APPDATA%\OpenMix\SoundboardCache`, `%APPDATA%\OpenMix\MediaCache` |
| Log and crash reports | `%APPDATA%\OpenMix\openmix.log`, `crash-<time>.txt` |
| Recordings and replays | `Documents\OpenMix Recordings` by default (configurable in **Settings > Audio & Recording**) |
| Plugin presets | `Documents\OpenMix Presets` |

## Keyboard

Tab and Shift+Tab move through the header, then each strip top to bottom,
then the buses.

| Control | Keys |
|---|---|
| Faders, gain and send knobs | Up/Down 1 dB (Shift: 0.1 dB), Page Up/Down 6 dB, Home 0 dB |
| HPF / LPF knobs | Up/Down 10 or 500 Hz, Page Up/Down 100 or 2000 Hz, Home off |
| Voice pad | Arrow keys move the puck (Shift: fine), Home resets |
| Plugin row | Enter open/add, Space bypass, Delete remove, Alt+Up/Down move, M menu |
| Processing key | Enter opens settings, Space switches on/off |
| Send key | Enter or Space switches, M or Shift+Enter opens level and pre-fader |
| Window buttons | Enter or Space |
| Name plate | Enter or F2 rename |
| Meter | Enter resets the clip lamp |
| Spectrum | Enter or Space opens the analyser |
| Buttons and pickers | Enter or Space |
| Record, save replay | Ctrl+Shift+R, Ctrl+Shift+S |
| Undo, redo a mix change | Ctrl+Z, Ctrl+Y (or Ctrl+Shift+Z) |
| Command palette: type to find a scene, track, pad, strip or action | Ctrl+K (arrows pick, Enter runs, Esc closes) |
| Soundboard pads | 1–9 and 0 while the Soundboard tab is shown; M opens a focused pad's menu |
| Media Player sidebar | Space play/pause, Delete remove track/queue item (`Shift+Delete` deletes from library) |
| Media Trim Editor | Space play/pause, Left/Right step (`Shift` 1 s), I/O set trim In/Out, Delete remove section |

These shortcuts work while OpenMix has focus. For keys that work in any
app, set up [global hotkeys](creator.md#global-hotkeys).
