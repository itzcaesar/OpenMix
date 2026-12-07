# OpenMix Roadmap

Goal: a VoiceMeeter-class virtual mixer for Windows. It needs low-latency ASIO/WASAPI I/O,
VST3 plugin hosting per strip, an XY voice/pan pad, several physical and virtual devices
at once, and eventually its own virtual audio driver so other apps see OpenMix as a
speaker and a microphone.

Each phase ends in a usable app. Do them in order. Phase 7 (the driver) is the only one
that needs kernel work, and everything before it works with a third-party virtual cable.

## Beyond VoiceMeeter

What OpenMix should do that VoiceMeeter doesn't, the phase each item lands in, and where it
stands:

| Feature | Phase | Status |
|---|---|---|
| Strips and buses added and removed at runtime (up to 8 and 8, A1-A4 / B1-B4) instead of fixed layouts | 3 | Done |
| VST3 chains on every strip **and** every bus, drag to reorder, wet/dry, per-slot bypass | 1, 5 | Done |
| Crash-safe plugin scanning and processing | 5 | Done (process probe + NaN/exception guard in-process by default; optional worker isolation in Settings) |
| Built-in neural-network denoise, no plugin needed | 4 | RNNoise and DeepFilterNet 3 done |
| Built-in pitch correction and voice changer (formant shift, robot, radio) | 4 | Pitch Correction & Voice Changer (Radio/Megaphone/Walkie/Phone/Intercom/Lo-Fi) done |
| **Per-app routing**: Spotify, a game or Discord on its own strip without changing the Windows default device | 3 | Done |
| Capture what any output device plays, no virtual cable | 3 | Done (device loopback + zero-cable Desktop exclude-self process loopback) |
| Auto-ducking (music dips when you talk), with any strip as the sidechain | 4 | Done |
| Soundboard with hotkeys | 4 | Done (40 pads across A-D, global hotkeys, waveform trim/fade/pitch editor, Myinstants browser) |
| Sidebar Media Player & Cinema video window | 4, 8 | Done (playlists/queue, WSOLA pitch/speed, DJ crossfade, Auto-LUFS, DMCA Safe, Trim/Sections editor, remote control) |
| Multitrack recording plus a **replay buffer** ("save the last 60 s") | 4 | Done (WAV + lossless FLAC, 3.8 GB WAV rollover, disk guard, wait-free replay) |
| Scenes: snapshot the whole mixer and switch with a hotkey | 6 | Done (crossfade + per-game/app foreground auto-switching + `.openmix` Rig Bundles) |
| Routing matrix with bus-to-bus feeds, and undo / redo of mix changes | 6 | Done |
| Per-send levels and pre-fader sends instead of on/off bus buttons | 4 | Done |
| Spectrum analyser and LUFS loudness per bus | 4 | Done (live post-EQ RTA overlay, RMS meters and loudness normalization done) |
| Latency compensation for plugin chains | 5 | Done |
| OSC remote control | 8 | Removed (replaced by Phone / WebSocket Remote) |
| Phone/browser remote, WebSocket API | 8 | Done (Phone Remote 2.0, QR PIN auth, 10-slot FX drawers, 5-mode 7.1 VoicePad, Hold pads) |
| Resizable UI with light and dark themes, channel colours and names | 8 | Done |

---

## Phase 0 - Scaffold (done)

- JUCE 9.0.5 + CMake + MSVC project, bundled ASIO
- 3 mono input strips: gain -> 3 VST3 slots -> XY pad -> fader/mute -> A1/A2/B1 sends
- 3 buses mapped to output pairs of one device, with fader, mute and meters
- Pad modes: Voice (tilt EQ, presence, echo) and Pan (constant-power pan, width)
- Session save/restore (device, strips, plugins + state, buses)

## Phase 1 - Build and stabilize the MVP  *(~1 week)*

- [x] Build Debug + Release, fix compiler warnings (CI builds Release on every push)
- [x] Test on WASAPI (built-in mic + headphones) and ASIO (interface driver, or ASIO4ALL)
- [x] Test loading, removing and replacing plugins while audio runs. Try a denoiser
      (RNNoise-based or DeepFilterNet) and a pitch corrector (Graillon / MAutoPitch)
- [x] Changing sample rate or buffer size while running must not crash or glitch for long
- [x] Autosave every 10 s (only when something changed; plugin state at most once a minute) and on exit
- [x] Core unit tests (plain C++, run in CI): filters, clock bridge, limiter, delay line

**Done when:** a mic runs through denoiser -> autotune -> pad -> A1 headphones for an hour
with no dropouts, and comes back exactly the same after a restart.

## Phase 2 - Multi-device I/O  *(~2-3 weeks, the hardest user-mode part)*

VoiceMeeter's key feature is that every bus can go to a different device: A1 to
headphones, A2 to speakers, B1 to a virtual cable for Discord.

- [x] **Master device** (usually ASIO or the A1 device) drives the mix clock
- [x] **Secondary devices**: one `AudioIODevice` each (`WASAPI IAudioClient3` low-latency with automatic shared fallback), joined to the engine
      through lock-free ring buffers (`ClockBridge` with tight ~3.3–5 ms wireless/USB mode)
- [x] **Drift correction**: the bridge measures how full each FIFO is and adjusts its
      resampler ratio by a few ppm (tested at +/-200 ppm with jitter in the core tests)
- [x] Sample-rate conversion when a device runs at 44.1k and the master at 48k
      (16-tap windowed sinc)
- [x] Per-bus device picker: an output pair of the main device or any Windows output
- [x] Inputs from secondary devices too, e.g. a USB mic alongside an ASIO interface
- [x] Device unplug and replug while running: the device goes silent, then reconnects

**Done when:** mic (USB) + interface (ASIO) -> A1 headphones, A2 speakers and B1
VB-Cable at the same time, for hours, with no drift clicks.

## Phase 3 - Virtual strips and app audio  *(~1 week)*

- [x] **Virtual input strips** (stereo) that read desktop or app audio: a strip can take a
      virtual cable's output as a Windows input device, or use device loopback (below)
- [x] Stereo hardware strips (L/R input pair), selectable per strip
- [x] Configurable strip count (add or remove strips at runtime: pure user-mode slots, so inputs scale without a driver)
- [x] WASAPI loopback capture as a strip source (what a device plays, without a cable)
- [x] **Per-app routing**: list running audio apps and assign each to a strip. Either use
      Windows' per-app output device setting (the same mechanism EarTrumpet uses) to send
      the app to an OpenMix virtual device, or use process loopback capture
      (`AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK`, Windows 10 2004+)

**Done when:** music, game and Discord audio each sit on their own strip with their own
fader, and the mic + effects go to B1 as Discord's input.

## Phase 4 - Built-in mixing tools  *(~2 weeks)*

Built-in so the basics work without third-party plugins:

- [x] Pro-Q 4 16-band dynamic/Mid-Side parametric EQ (slopes up to 96 dB/oct), 6-style Pro-Suite compressor (with `TTM` 3-band upward/downward mode & 0–200% Mix), Pro-Suite gate, de-esser, ducking (with Hold), reverb (Brightness/HPF), true-peak strip limiter, and live `Simple` / Advanced UI toggle per processor popup; safety limiter per bus
- [x] Bus EQ and compressor, VST3 inserts on every bus; safety limiter per bus
- [x] Solo, mono, polarity invert, per-send levels (send matrix instead of on/off)
- [x] Ducking: lower music when the mic talks (sidechain from one strip to another)
- [x] Recorder: every bus and/or strip to 16-bit, 24-bit or 32-bit float WAV (`juce::AudioFormatWriter::ThreadedWriter`) with selectable output folder
- [x] Meter improvements: peak hold (Off / 1.5 s / 4 s / Infinite) with a held-peak readout, latching clip lamp, LUFS on buses
- [x] RMS alongside peak on the meters (solid bar inside the peak ladder, on strips, buses and the soundboard)
- [x] Loudness normalisation per bus: slow gain towards -14 / -16 / -23 LUFS, clamped to +/-12 dB, saved with the session and scenes
- [x] Built-in neural-network denoise: RNNoise (light, 10 ms frames, any sample rate)
- [x] DeepFilterNet 3 as a "high quality" option (more CPU, adds fixed latency via external model archive; about 53–60 ms)
- [x] Built-in pitch correction & voice changer (`Pitch Correction` built-in plugin: FFT-YIN + TD-PSOLA with phase-aligned `Mix`; `Voice Changer` built-in plugin: AM Radio, Megaphone, Walkie-Talkie, Telephone, Intercom, Lo-Fi Bitcrush)
- [x] Replay buffer: keep the last 30-120 s of one bus in RAM, save on Ctrl+Shift+S
- [x] Soundboard: 40 pads across 4 pages (WAV/MP3/FLAC/Ogg/AIFF + MediaFoundation M4A/AAC), keys 1-9 and 0, own volume and bus sends, plus built-in Myinstants browser & local cache
- [x] Media Player & Cinema: sidebar **Media Player** tab with hardware/software video playback, portrait orientation, 5.1/7.1 downmix, pop-out Cinema window, playlists/M3U8 & drag-reorder Queue, dual-deck crossfade, WSOLA pitch/speed, Auto-LUFS, DMCA Safe (`B` bus mute), Trim/Sections/A–B Loop editor, and track-to-Soundboard drag slicing
- [x] Spectrum analyzer per bus (FFT on a UI-side FIFO copy, never on the audio thread)
- [x] Per-strip HPF/LPF (20 Hz-1 kHz / 1-20 kHz) with on/off, before the EQ; saved in sessions and strip presets
- [x] Per-strip presets: save/recall a strip's sound under a name (missing plugins skipped on recall)
- [x] Solo-safe per strip (in the strip menu); latency compensation, a per-strip `LATENCY` readout with a
      click-for-breakdown menu, and per-strip direct monitoring (the monitor bus hears the mic before processing)

## Phase 5 - Plugin hosting hardening  *(~2 weeks)*

- [x] **Out-of-process plugin scanning** (a child process scans each plugin; a crash only
      marks that plugin as bad) plus a `KnownPluginList` cache and a blacklist
- [x] Load plugins asynchronously with a "loading..." state on the slot
- [x] Per-slot bypass, drag to reorder slots, 6 slots per strip, wet/dry mix per slot
- [x] **Latency compensation**: read `getLatencySamples()` and align strips paired in the same `Link group` (`1–4`) on a shared active bus without delaying independent game/app strips
- [x] Plugin presets: save and load per slot, A/B compare
- [x] Optional VST2 hosting, opt-in only (`-DOPENMIX_ENABLE_VST2=ON -DVST2_SDK_DIR=...`): JUCE_PLUGINHOST_VST on, PluginScanner scans VST + VST3, same slots/presets/latency handling. OFF by default and off in CI; the SDK is never in the repo. Only usable if you already own the old SDK / licence: Steinberg stopped issuing new VST2 licences in Oct 2018, so this cannot be shipped in a release build for new developers.
- [x] **Crash-safe plugin loading**: before a plugin is loaded into the mixer, it is started
      in a child process (`OpenMix.exe --probe-plugin <file>`, create + prepare + one silent
      block). A plugin that crashes or hangs while starting is blacklisted instead of taking
      the mixer down. On by default (Settings), and a failed probe is retried from
      "Retry skipped plugins".
- [x] **Optional out-of-process audio rendering:** in Settings (*Isolate plugin audio in separate worker processes*), each insert chain can run in a child process using a non-blocking shared-memory block ring. A watchdog kills a hung worker or detects a crash, disables the offending slot, and restarts the remaining chain with latency-matched dry fallback (+2 callback blocks latency). Default hosting runs zero-IPC-latency in-process across parallel audio workers with per-slot NaN/exception isolation.

## Phase 6 - XY pad extensions  *(~1-2 weeks)*

- [x] **Color mode**: X/Y blend between 4 corner EQ presets (Warm, Bright, Radio, Close)
- [x] **Space mode** (stereo): pan + distance with early reflections
- [x] **Binaural 5.1/7.1 surround positioning (`3D 7.1` mode)**: virtual 7.1 speaker stage with Woodworth spherical-head ITD, head-shadow ILD, front/rear pinna concha filtering, and a sparse pinna + early-reflection stage run as direct taps (same output as the old convolution at about 1/14 of the CPU)
- [x] **Snapshots (`S1–S4`) + Pad automation**: store and recall all 5 XY modes with smooth audio-thread glide (`Instant`–`4.0 s`), global desktop hotkeys (`RecallPadSnapshot`), and phone/WebSocket triggers

## Phase 7 - Own virtual audio driver  *(~1-2 months, kernel work)*

This removes the need for VB-Cable on virtual (`B`) buses and replaces the
reserved **Virtual Cable** strip (slot 9, Workaround #1, kept only until
OpenMix can afford EV driver signing). **One** installed driver exposes a
set of virtual endpoints; adding buses in the mixer never requires adding extra
drivers per bus. Full architecture and engineering checklist:
[`docs/VIRTUAL_DRIVER.md`](docs/VIRTUAL_DRIVER.md).

### 7a. Virtual WDM driver (what Discord, OBS and games see)
- [ ] **Single driver, multiple endpoints:** Prefer **ACX (KMDF)**
      (`AcxCircuit`, `AcxStream`, `AcxFactoryCircuit`, RT packet streaming;
      modern replacement for PortCls), keeping Microsoft's **SysVAD** (WaveRT)
      sample as a fallback reference
- [ ] **Fixed or explicitly managed endpoint pool** (e.g. `B1–B3` capture
      endpoints with `KSNODETYPE_MICROPHONE`, plus optional virtual render
      inputs with `KSNODETYPE_SPEAKER`), avoiding PnP endpoint churn when `+ Bus`
      or `Remove bus` is clicked mid-stream
- [ ] **Zero-blocking WaveRT / RT-packet data path:** Shared-memory ring buffer
      + asynchronous inverted-call `DeviceIoControl` bridge to `OpenMix.exe`,
      with defensive kernel index masking (`idx & mask`) against untrusted
      user-mode indices
- [ ] **Offline/stall safety:** Emit digital silence (`0`) on capture endpoints
      when `OpenMix.exe` is closed/stalled, and keep advancing the WaveRT cursor
      on virtual render endpoints so playing apps never freeze
- [ ] **Clocking & formats:** Native `32-bit float` (plus `24/16-bit PCM`) at
      `48 kHz` stereo; start with a QPC-paced kernel timer bridged through
      OpenMix's `ClockBridge`, with optional master-clock slaving + kernel QPC
      watchdog fallback later
- [ ] **Self-loopback exclusion:** Hide OpenMix's own virtual render endpoints
      from WASAPI loopback menus once bridged directly over shared memory
- [ ] **VM testing & Driver Verifier:** Develop in a VM with WinDbg; run Driver
      Verifier (Pool Tracking, Deadlock Detection, Special Pool) and stress
      `OpenMix.exe` kill/restart, sample-rate switches, and `D0`/`D3` sleep/wake
- [ ] **Signing & installer:** Test-signing (`bcdedit /set testsigning on`) in
      dev; for release, sign `.cab` with an **EV Code Signing Certificate**
      (hardware token / Cloud HSM) and submit to **Microsoft Partner Center**
      for **Attestation Signing** (cross-signing is deprecated/blocked on modern
      Windows 11). Add an optional `pnputil` driver component to `installer/OpenMix.iss`

### 7b. Virtual ASIO driver (user-mode COM DLL; lets a DAW connect to OpenMix)
- [x] Shared-memory ring ABI (`driver/shared/OpenMixDriverABI.h`) + engine bridge (`Source/engine/DriverBridge.h/.cpp`) with `idx & mask` bounds clamping and stall-silence fallback
- [x] User-mode COM DLL (`driver/OpenMixASIO/OpenMixAsio.cpp`, `OpenMixASIO.dll`) implementing `IASIO`, registered under `HKLM\SOFTWARE\ASIO\OpenMix ASIO` (`regsvr32`), exposing `B1–B4` virtual capture channels and `In 1–2` render channels in step with `OpenMix.exe`

## Phase 8 - Product polish  *(~2 weeks)*

- [x] System tray icon, start with Windows, start minimized
- [x] Phone / WebSocket browser remote (`http://<PC>:8080/`, `GET /api/state`, `POST /api/command`, `ws://.../ws`) with LAN link, QR code, strip FX toggles & VoicePad snapshots/glide (legacy OSC/MIDI remote removed)
- [x] Dark/light themes, resizable UI (laptop to desktop), channel names and colours, embedded Inter + JetBrains Mono typography with smooth AA toggle, 6-tab settings window
- [x] Compact mode with narrower strips and buses (one accent colour, amber)
- [x] Desk UI: narrow identical columns with collapsible labelled sections on strips (Input / Processing / Insert / Sends) and buses (Output / Processing / Insert / Analyser / Limiter / Loudness); gain, HPF, LPF and send-level knobs, Ø/MONO keys, dynamic per-column fader bay fitting all 6 insert slots with an aligned coloured name plate
- [x] Bus groups: Hardware (A1-A4) and Virtual (B1-B4) with group labels and a divider; custom bus names (group stays slot-based); "+ Bus" asks for the group, then an optional name
- [x] Limiter gain-reduction meter per bus; MON key for the monitor bus
- [x] Bottom status bar: LIVE/OFFLINE pill, engine CPU%, scan/recording/locked badges, clickable Web Remote service chip, right-aligned audio device capsule
- [x] Real-time SSE2 SIMD & multi-core audio engine optimization pass: zero-syscall `AudioWorkerPool` Dekker wakeups + `_mm_pause()` spin-wait across Pro-Suite strips/buses, permanent worker `FTZ/DAZ` denormal flushing, quiescent silent-strip & silent-bus fast-paths, lock-free idle `Soundboard` fast-exit, 4-phase stereo SSE2 `TruePeakDetector`, 4-wide XMM `Reverb` comb banks, 64-sample SSE2 `TTM` crossovers, `__m128d` `KWeighting`, and 8-wide SSE2 `AudioSafety`
- [x] Crash handler + log file; "safe mode" start that skips plugins
- [x] Installer (Inno Setup, built by CI for tags); app and installer signed by CI once a certificate is added (docs/SIGNING.md). Driver signing still open
- [x] Update check (opt-in, GitHub releases)

## Phase 9 - Release

- [x] **Licensing decision:** OpenMix is released under AGPLv3, using JUCE under its AGPLv3
      option (a closed-source release would need a JUCE licence)
- [x] Docs: README with a Discord/OBS quick start
- [x] Troubleshooting guide (buffer sizes, ASIO tips, common device problems)
- [x] Beta testing on different hardware (Realtek, USB headsets, Focusrite/Behringer ASIO)

---

## Architecture target (after Phase 7)

```
 Hardware inputs (ASIO / WASAPI) ─┐
 Virtual inputs (OpenMix driver) ─┼─> Strips: gain -> built-in dyn/EQ -> VST3 chain -> XY pad -> fader
 Loopback capture ────────────────┘                                   │
                                                                      ▼
                                              Send matrix -> Buses (EQ, comp, VST3, limiter, fader)
                                                                      │
                     ┌──────────────────┬─────────────────────────────┼─────────────────┐
                     ▼                  ▼                             ▼                 ▼
              A1 (ASIO master)   A2 (WASAPI + resampler)   B1/B2 (OpenMix driver)   Recorder
```

## Rules that apply to every phase

- **Audio thread:** no allocation, no locks that can block (try-lock only), no file I/O, no logging
- Every parameter the UI changes is an atomic and is smoothed on the audio thread
- Test each change with the smallest buffer you use day to day (64-128 samples on ASIO)
- Keep a "known good" session to check that nothing changed (load it, compare the sound)
