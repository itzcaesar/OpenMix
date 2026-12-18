# Changelog

The full changelog lives in the repository at
[`CHANGELOG.md`](https://github.com/itzcaesar/OpenMix/blob/main/CHANGELOG.md).
This page is a summary; it does not duplicate the file, so the repo file
stays the single source of truth.

## 0.1.74 (2026-12-18)

### Returning to the 0.1 series

The app, installer and GitHub tag now agree on v0.1.74. The archive uses
publication order from v0.1.0 through v0.1.73. Older executables still
display the build numbers they shipped with.

The transition build listed as v0.1.73 can update through **Settings >
Updates & About**. If an older build reports that it is up to date,
download the [latest release](https://github.com/itzcaesar/OpenMix/releases/latest)
once. Use the installer for an installed copy or the ZIP for a portable copy.
Automatic update checks resume after the manual update.

## 0.1.73 (2026-12-18)

This transition build recognizes the new release order and prevents
rollbacks to older releases.

## 0.1.72 (2026-12-18)

Virtual microphone outputs recover from brief audio shortages without
increasing the buffer target when the cable and mixer use the same block
duration. OpenMix preserves available audio and smooths the transition
back to live speech. The [dropout log](troubleshooting.md#the-status-bar-counts-xruns)
shows the initial shortfall in frames.

## 0.1.71 (2026-12-17)

OpenMix handles late browser audio without queuing silence ahead of it.
Single-app strips can play directly through larger callbacks, and grouped
apps keep their independent volume and mute controls. The
[dropout log](troubleshooting.md#the-status-bar-counts-xruns) distinguishes
Windows capture interruptions from mixer buffer underruns.

## 0.1.70 (2026-12-17)

OpenMix reduces clicks when Windows delivers browser audio late.
It adjusts the affected capture buffer as needed. The
[dropout log](troubleshooting.md#the-status-bar-counts-xruns) now includes
input buffer timing and packet sizes.

## 0.1.69 (2026-12-17)

[APP 2X](setups.md#hear-apps-only-through-openmix) checks live Windows playback
before warning. Hover over the input to see which app and bus share an output.
Sending an app to A1 alone no longer triggers the warning.

## 0.1.68 (2026-12-17)

[Mix several Windows apps on one strip](strips.md#mix-windows-apps).
Each app has its own volume, mute and automatic reconnect. The apps share
the strip's effects and sends. Mixing adds no extra audio block.

## 0.1.67 (2026-12-17)

Right-click a [processing button](strips.md#built-in-controls) to hide it on one strip or every strip.
The same menu works on [buses](buses.md#choose-which-bus-controls-to-show).
Undo keeps any controls you had already hidden.

## 0.1.66 (2026-12-17)

Choose [which built-in controls to show](strips.md#built-in-controls) on every strip or bus, or adjust one channel at a time. Hidden effects keep processing audio. The phone remote and saved desk layouts follow your choices.

## 0.1.65 (2026-12-16)

Press **Ctrl+Shift+M** to [mark a moment in a recording](creator.md#recording-markers).
[Audio health](troubleshooting.md#adaptive-buffering) now recommends a buffer size based on recent load and dropouts.

Use [acoustic echo cancellation](strips.md#acoustic-echo-cancellation) to reduce speaker bleed in a mono mic, or add [Analog Saturation](plugins.md#analog-saturation) to a strip or bus.

## 0.1.64 (2026-12-16)

Click the CPU meter to open [Audio health](troubleshooting.md#audio-health). See CPU spikes, dropouts, device latency and clock correction while you adjust the mixer.

Use [routing protection](buses.md#routing-protection) to keep a strip out of a bus across scenes, remote commands and indirect feeds. For example, keep Discord out of the mix you send back to callers.

## 0.1.63 (2026-12-15)

If an exclusive Windows output accepts a small buffer but cannot keep up, OpenMix retries the device's default buffer. It also detects when Windows reports playback but stops delivering audio callbacks. Enable **Auto restart audio engine** for automatic recovery or press **Ctrl+R** to restart manually.

Pausing an app no longer trains the mixer clock on timer-generated silence. When a small mixer buffer feeds a much larger output, OpenMix keeps a little more audio ready to handle uneven callback timing. See [Troubleshooting](troubleshooting.md#lowering-latency) for buffer advice.

## 0.1.62 (2026-12-14)

OpenMix ASIO now sends high-resolution timestamps and clears excess queued audio when a DAW reconnects. Short buffers need fewer worker handoffs. If you still hear crackles at 64 frames, try 128.

DMCA Safe music and previews stay out of bus feeds and bus recordings. The local **Mix** file still includes music. OpenMix also reports incomplete recordings and replay exports, keeps plugin bypass aligned and handles large playlists, phone reconnects and fast Stream Deck dial turns more smoothly.

## 0.1.61 (2026-12-14)

OpenMix now offers exclusive mode itself. When the main device is ASIO (or exclusive WASAPI) and a bus plays on a real Windows output in shared mode, such as laptop speakers on A2 next to headphones on an audio interface, it asks once whether to play that bus in step. **Use exclusive mode** turns it on; **Not now** isn't asked again for that device, and the bus's output menu still has the option.

## 0.1.60 (2026-12-14)

A bus on a second Windows output device can now use **Exclusive mode** (in its output menu), the same idea as VoiceMeeter's WDM driver: OpenMix gets the device to itself, past Windows' mixer and the device's sound effects, at its smallest buffer. Laptop speakers on A2 no longer lag headphones on an ASIO interface by 40 ms or more. The bus button shows **EXCLUSIVE** while it's on, sessions keep the choice, and if Windows refuses, the bus stays in shared mode and says so. It isn't offered for virtual cables. See [Buses](buses.md#output).

## 0.1.59 (2026-12-13)

DeepFilterNet noise removal now delays your voice 20 ms less (33 ms at 48 kHz with 128-sample buffers, 40 ms on larger ones). **Download** in the NR panel gets the official low-latency model, and OpenMix switches to it as soon as it's installed; the standard model keeps working until then. If people hear your voice doubled or echoing with noise removal on, your voice is reaching them twice, usually because one app uses your raw mic and another uses OpenMix: see [Troubleshooting](troubleshooting.md).

## 0.1.58 (2026-12-13)

ASIO interfaces now work as they should: their inputs open, so a mic on a Focusrite or similar interface goes straight onto a strip under **Main device** (what VoiceMeeter calls the ASIO patch) instead of through a slower Windows input device. ASIO setups saved by earlier versions get their inputs back on the next start. A new Stream Deck plugin (`OpenMix.streamDeckPlugin` on the release page) handles mutes, faders and dials, scenes, soundboard pads, recording and the replay buffer. The Command Palette (`Ctrl+K`) is back without the crash that removed it, and the phone remote page no longer mentions the removed OSC and MIDI remote.

## 0.1.57 (2026-12-13)

This release brings the 0.1.57-unreleased changes below, whose installer never went out. It also fixes a crash that could happen when the media player was closed while a web link was still loading: the helper download and lookup now stop right away instead of being cut off.

## 0.1.57-unreleased (2026-12-12)

The media player's shuffle, previous, next and repeat buttons are now icons with tooltips. The processor editors explain their toolbar buttons on hover, and the tooltips and Simple-mode help are rewritten in plain words. Bus headers show the bus ID (such as B2), the Noise removal editor gives its graph more room, and the loudness box simply says Off.

## 0.1.56 (2026-12-12)

In the processor editors, the toolbar button with the built-in presets is now called Factory, so it's no longer confused with the Presets button in the header, which holds your saved presets. The help line under each graph is rewritten in plain words and fits on one line.

## 0.1.55 (2026-12-12)

Double-click the icon on a strip or bus name plate to open the icon browser. In the right-click menu, the Icon list is back, and the Colour and Icon rows now show the current colour and icon: click a row to open the colour wheel or the icon browser, or hover it for the list.

## 0.1.54 (2026-12-12)

The icon browser now takes arrow keys: move the outline around the grid while you type and press Enter to pick. In Settings, the Plugins tab says plainly when no plugins have been found yet, each card keeps a single amber button for its main action, and the plugin folder tags are easier to read in the light theme.

## 0.1.53 (2026-12-12)

Added an **Icon browser**: choose "Icon" in a strip's or bus's menu to pick from a searchable grid
of every name-plate icon instead of a long submenu.

## 0.1.52 (2026-12-12)

Clearer wording: the note beside the red **Disconnected** badge now says what to do, and the
low-latency option in Settings > Audio is described in plain words. Configure Hotkeys is a plain
button like Routing Matrix.

## 0.1.51 (2026-12-12)

Small desk tidy-up: open sections no longer show an amber lamp (folded ones still do when
something inside is on), long source names squeeze before they are cut short, and the fader scale
ends at -∞ instead of "inf".

## 0.1.50 (2026-12-12)

Removed the **Command Palette** (`Ctrl+K`), which could crash OpenMix when opened. The amber dot
before a strip's input name no longer lights for gain, filters, polarity or mono.

## 0.1.49 (2026-12-12)

Hidden and folded strip parts are now saved in the session, so they survive a restart and travel
with rigs. A red **Disconnected** badge in the status bar shows when a mic or output device drops
out, and clicking it restarts the audio engine; a mic moved to another USB port is found again by
itself. Closed apps on app strips now show a calm amber WAIT chip instead of a red alarm. Added a
screen eyedropper to the custom colour picker, 12 more name-plate icons and a setting to hide the
dropout count. Graphite fader caps are back as the default, with cream as an option.

## 0.1.48 (2026-12-11)

A visual polish pass on the desk: softer faceplates, cream fader caps like the app icon, shaded
knobs, calmer meters and an amber lamp on open sections with something engaged. Empty soundboard
pads are now dashed outlines, and the Noise removal panel is laid out on one grid. Fixed the
light theme's processor graph windows, whose readouts were unreadable dark-on-dark, and lit popup
keys that were hard to read in the light theme.

## 0.1.47 (2026-12-11)

Added **Voice Clean-up** (breath, plosive and mouth-click reduction) in the Noise removal panel,
seven **Factory voice presets** (Podcast, Deep Radio, Bright Streamer, Calls, Gaming Headset Mic,
Singing, Clean) that change only built-in processing, a 10-second **Level history** graph per strip
(input/output, compressor reduction, gate state), a more realistic **VoicePad Space** mode with
distance falloff and a room tail, and SHA-256 verification for in-app updates. Also removed empty
OBS / Media Keys cards that showed on every settings tab.

## 0.1.46 (2026-12-10)

Stability release for the **Media Player** and recorder: Up Next items are kept until a crossfade
actually commits, late streams fade in cleanly, live speed/pitch edits are throttled, partial
stream downloads can no longer poison the cache, Queue-tab drag and filtered deletes hit the right
rows, and library deletes ask first. Also fixed multitrack stem drift, a replay-buffer race on
reconfigure, and a UI stall when switching OBS scenes.

## 0.1.45 (2026-12-09)

Added **Preview Quality** (`Auto` / `360p` / `480p` / `720p` / `Full`) selection with smooth 2x2
downsampling, a draggable bottom-edge resize handle + height presets for the small sidebar preview
window, smaller `240x170` minimum Cinema pop-out size, `Session` persistence for both settings, and
a fix ensuring right-clicking **Hot Cues (`C1`–`C4`)** clears them cleanly without re-triggering on
mouse release.

## 0.1.44 (2026-12-08)

Fixed `.m4a`/AAC seek hangs causing silent audio playback, switched YouTube video caching to
decodable progressive muxed MP4 with single-pass direct HTTP caching, fixed Play/Pause state and EOF
replay, and refined the **Media Player** UI with clearer `Shuffle`/`Repeat`/`DMCA Safe`/`Fav`
labels, labeled **`Hot cues`** (`C1`–`C4`), centered artwork previews, and cleaner section dividers.

## 0.1.43 (2026-12-08)

Improved **Media Player** startup and track-loading responsiveness by eliminating bulk background
playlist downloads on launch, starting playback before background waveform/BPM/artwork scans, caching
`yt-dlp.exe` discovery and lightweight playlist counts, and clipping the mini-waveform playhead
cleanly inside its rounded border.

## 0.1.42 (2026-12-08)

Added reliable local stream caching & H.264 **YouTube video playback** with background
next-track prefetching, **`+ New Playlist...`** in the playlist selector, multi-select track
batch actions (`Ctrl+A`, `Shift/Ctrl+Click`), playlist cloning & deletion (keep or purge tracks),
one-click cached stream cleanup, and fixes for **`PLAY ON`** bus key lighting, silent decode
masking, remote track context menus, **MiniNowPlayingBar** live/loading readouts, and
**About OpenMix** button sizing & separators.

## 0.1.41 (2026-12-08)

Added **Studio Echo** & **Vocal Harmony** built-in DSP inserts, **Multi-Track ReplayBuffer**
folders + **90 s Buffer Health & Dropout Telemetry**, **Command Palette (`Ctrl+K`)**,
**OBS WebSocket v5 Auto-Sync** (live Auto-DMCA & scene mirroring), and **Media Player**
power upgrades (YouTube / YouTube Music / SoundCloud / web playlist link resolver, Hot Cues `C1–C4`,
Auto-BPM, 24-bit WAV/FLAC track bounce, and Windows SMTC Media Keys), plus crisper **Mixer / View / Setup**
menu separators and **About OpenMix** author attribution.

## 0.1.40 (2026-12-07)

Matched **Cinema** and **Media Editor** window frames to OpenMix's dark/light custom
`26 px` title bar and updated sidebar preview and Cinema sizing to support up to `16:9`
widescreen cleanly while preserving natural scaling for all video aspect ratios.

## 0.1.39 (2026-12-07)

Added an advanced **Media Player** tab to the right sidebar alongside **Soundboard**
(with a compact `MiniNowPlayingBar`, pop-out **Cinema** video window, playlists/queue with
drag-to-reorder, dual-deck crossfades, WSOLA pitch/speed, Auto-LUFS, DMCA-Safe stream
bus muting, selectable Auto-Duck depth, trim/fades/sections/A–B loop editor, surround 5.1/7.1
downmix, portrait rotation, `.openmix` Rig Bundle packaging, track-to-pad drag slicing,
and a Phone Remote **Media** view with artwork & section cues).

## 0.1.38 (2026-12-07)

Fixed the sidebar Soundboard collapsing its pads when widened past ~`400 px`
(`SoundboardPanel::setSidebarMode`), clamped sidebar width and header stepper
cleanly on narrow windows, and prevented page indicator truncation in compact
browser footers.

## 0.1.37 (2026-12-07)

Consolidated noise removal onto a single **DeepFilterNet 3** model alongside
**RNNoise** (automatically mapping older `low latency` session settings cleanly),
and fixed the DeepFilterNet double-voice and dropout issues with constant worker
buffering, clean ONNX cold-load synchronization, and clickless dry/wet transitions.

## 0.1.36 (2026-12-06)

Fixed the Windows 10/11 `CreateProcessW` flag conflict (`DETACHED_PROCESS | CREATE_NO_WINDOW`)
so the in-app updater reliably starts the installer/portable swapper and
relaunches OpenMix, unified `restartApp()` onto the same System32-resolved
detached helper, resolved `cmd.exe`/`regsvr32.exe` from System32 for elevated
firewall and ASIO actions, guarded child-process argument bounds, and cleaned up
stale update installers automatically.

## 0.1.35 (2026-12-06)

Hid visible scrollbars across the Soundboard Browser, sidebar, console desk, and
dialogs while keeping mouse-wheel scrolling; made soundboard pad triggering
instant from sample 0; made waveform sections in the sound editor draggable by
their body and edges; split the compact sidebar browser pagination/status
footer; and fixed Wikimedia Commons (429), Openverse CC (401), and source
error messages.

## 0.1.34 (2026-12-06)

Added Bus DCA link groups (**Bus Group 1–4** + Fader groups Bus tab), independent
soundboard **Pitch**, **Speed**, **Reverse**, **Normalize**, waveform speed/pitch
sections, per-pad bus routing & strip ducking, loop crossfades, and Phone Remote
duration/colour/badge sync; moved **Soundboard Browser** into the sidebar with
Wikimedia Commons & Openverse CC sources; added multi-action **Macro** hotkeys,
titled menu section headers, reliable post-update relaunch, and a resizable
Markdown release notes viewer in the update modal.

## 0.1.33 (2026-12-06)

Folded strips and buses include input/output selectors (and EQ/Comp on folded
buses); recording defaults to all buses and strips plus a combined Mix file with
WAV, FLAC, and MP3 support; the Routing matrix resizes responsively; and desk
sections and Compact desk mode were removed.

## 0.1.32 (2026-12-06)

Folded strips now include GAIN, HPF, LPF, and Sends controls and size uniformly
to the longest active strip name; maximised windows fill edge-to-edge without
a border gap.

## 0.1.31 (2026-12-06)

Strip and bus name plates now use white text on every colour except Tape and
White, which use black text.

## 0.1.30 (2026-12-06)

The soundboard has 10 pads a page, played with keys 1-9 and 0; pads and pad
hotkeys from earlier versions keep their page and slot. The sidebar floats as
a rounded panel, closing it no longer flashes a scrollbar, and a maximised
window has no gap at the screen's edge.
## 0.1.29 (2026-12-06)

Pop-ups (voice pad, EQ, sends and the rest) open again with GPU rendering on,
and mono sources such as 1-channel VB-Audio cables play in both ears instead
of the left only.
## 0.1.28 (2026-12-06)

The sidebar is a solid panel with new sections: scenes, recorder, a routing
grid, loudness, mic check, apps, notes and hotkeys. Sections collapse,
reorder and the sidebar resizes. Strips can duck under another strip, remember
settings per app and be saved as templates. Crackles show a warning, the desk
can be mixed from the keyboard, and the window draws on the GPU for smoother
animation (**Setup > GPU rendering**).
## 0.1.27 (2026-12-05)

The soundboard moved to a sidebar on the right (the **Sidebar** key, Ctrl+B
or **View > Sidebar**), which steps aside on narrow windows. Hover highlights
are green and include the hovered strip itself, and a highlight no longer
sticks. Folded desks keep their section labels and names readable, the input
title is centred, and the mini and meters windows use the dark title bar.

## 0.1.26 (2026-12-05)

The desk is more interactive. Hover a name plate to see its routing, drag a
strip onto a bus to send it there, and drag strips and buses to reorder them
with a slide. Right-click a section header to collapse or hide it; hiding,
removing a strip and drag routing can be undone from a short note. Faders and
knobs show their value while dragged, and faders stick at 0 dB. Press **?**
for every shortcut.

## 0.1.25 (2026-12-05)

App strips no longer show a quiet app (such as a browser after a restart) as
not running. **Setup > Session history** restores the session from earlier,
**View > Mini window** gives you mutes and meters in a small always-on-top
window, **View > Big meters window** shows big bus meters with loudness, and
each bus's analyser graphs the last hour of loudness.

## 0.1.24 (2026-12-05)

Folding is now one switch for the whole desk (the **Fold** key or
Ctrl+Shift+F), and buses fold too. Strips can be locked, start a labelled
desk section, and A/B compare their processing. A fader group can be spilled
so only its strips show, each scene can have its own fade time, and the update
check no longer fails with HTTP 403 when GitHub limits requests.

## 0.1.23 (2026-12-05)

A folded strip keeps its real fader and meter, so it still mixes while
folded. Click its name plate to unfold it, or drag the plate to move it.

## 0.1.22 (2026-12-05)

Buses get **Show on this bus** (hide sections, the MON key or the latency
readout, or switch the voice pad off), and strips can hide their CLIP lamp.
Strips can be set Narrow, Normal or Wide, and one strip's look can be copied
to the selected strips. Strips and buses take a note, shown as a tooltip.
Each scene can recall only some parts of the mix (faders, mutes, sends or
processing), and the phone remote hides what the desk hides.

## 0.1.21 (2026-12-05)

Inputs renumber by their place on the desk, so after dragging a strip the
headers read Input 1, 2, 3 from the left again (custom names stay). Each
strip's menu has **Show on this strip**, which hides its Processing, Inserts or
Sends, its Solo and SAFE keys or its latency readout, and can switch its voice
pad off.

## 0.1.20 (2026-12-05)

Fader groups: **Mixer > Fader groups...** gives each link group a master fader
and mute that move its strips together without touching their own faders.
Strips can be folded down to their name, meter and mute, desk layouts (order,
colours, icons, folds and sections) can be saved and loaded from **View > Desk
layouts**, and a CLIP lamp in each strip's INPUT header stays lit after the
input hits full scale until you click it. The phone remote, hotkeys and routing
matrix now list strips in desk order.

## 0.1.19 (2026-12-05)

Buses can be rearranged too: drag a bus's name plate sideways to move it within
its Hardware or Virtual group, and the order is saved with the session.

## 0.1.18 (2026-12-05)

Input strips can be rearranged: drag a strip's name plate sideways and the
order is saved with the session. Buses get name plate colours and icons like
strips, with 26 preset colours and a custom colour picker, and most knobs,
processor handles and Settings lists let you type an exact value.

## 0.1.17 (2026-12-04)

The phone remote stays live. Once a phone connected, OpenMix's updates to it
failed, so meters and changes made on the desktop froze on the phone; they now
arrive as they happen. The **Allow through firewall** button shows only when
Windows would block phones, presets can be deleted (to the Recycle Bin) and ask
before being replaced, and bus EQ presets leave out the strip-only HPF/LPF.

## 0.1.16 (2026-12-04)

The in-app updater works again. It used to download the installer and then say
"Could not start the installer", because the file was still open when it tried
to run it. Install this version by hand once (from 0.1.15 or earlier); later
updates work from inside OpenMix.

## 0.1.15 (2026-12-04)

A phone remote that works out of the box. The installer adds a Windows Firewall
rule so phones on a **Public** network can reach OpenMix, and older installs get
an **Allow through firewall** button in the QR popup. The remote page is rebuilt
with the desk's colours and name plates, light and dark themes, bottom tabs and
an offline banner. Every processor and the Voice Pad can save and load presets,
and the no-input warning starts off.

## 0.1.14 (2026-12-04)

Steadier virtual cable outputs. A bus playing into a Virtual Audio Cable (VAC)
no longer keeps dropping out when the cable's clock runs off `48 kHz` (VAC ran
`1.1`-`1.5%` fast once Discord listened): OpenMix measures the real speed,
follows it as it wanders, and keeps it when the cable resets. Sync buffers stay
at the size they grew to after a dropout instead of dropping out again. The
xruns tooltip shows each bus output's buffer and block sizes, and `openmix.log`
records every dropout with both sides' measured rates. Running the app tests
no longer replaces your saved session.

## 0.1.13 (2026-12-03)

Latency reduction pass. DeepFilterNet 3 noise removal is `27 ms` faster at
`128` samples / `48 kHz` (`70 ms` to `43 ms`), and the new **DeepFilterNet 3
(low latency)** model adds about `23 ms`. Per-strip **Direct monitoring** lets
the monitor bus hear a mic before processing, and clicking a strip's
`LATENCY` readout shows a breakdown (noise removal, lookaheads, plugins,
limiter, source sync buffer, alignment and the main device). One-channel
device mics are now processed once instead of twice, the `3D 7.1` binaural
mode uses about 1/14 of the CPU with the same sound, and device/app sync
buffers settle lower (`2 ms` minimum margin) without cycling back to a size
that dropped out.

## 0.1.12 (2026-12-02)

Real-time audio engine and SSE2 SIMD DSP optimization pass (`1.95x` faster 4-strip
streamer mix and `5.29x` faster 8-strip heavy Pro-Suite console at `128` samples
/ `48 kHz`): zero-syscall `AudioWorkerPool` Dekker wakeups, permanent worker
`FTZ/DAZ` denormal flushing, and broadened multi-core dispatch across all
Pro-Suite processors; quiescent silent-bus fast-path with instant wake and
lock-free idle `Soundboard` fast-exit; 4-phase joint stereo SSE2
`TruePeakDetector` (`3.62x` faster), 4-wide `__m128` XMM comb-bank `Reverb`
(`1.57x` faster), 64-sample SSE2 `TTM` LR4 crossovers, `__m128d` `KWeighting` &
`blockMeanSquare`, and 8-wide SSE2 `AudioSafety` + `DcBlocker::processStereo`
(`7.15x` faster); plus a 9-strip parallel `AudioWorkerPool` queue bounds fix and
new SIMD parity & engine regression tests.

## 0.1.11 (2026-12-02)

Low-latency secondary WASAPI (`IAudioClient3`, `>= 128` samples with automatic
shared fallback) + tight `3.3–5.0 ms` `ClockBridge` headroom for 2.4 GHz
wireless dongles, USB mics, extra bus outputs, and app/desktop capture;
zero-cable **All desktop audio (except OpenMix)** strip source
(`PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE`); explicit `WASAPI Shared`,
`WASAPI Low-Lat` (`WASAPI LL`), and `WASAPI Excl` driver buttons with corrected
status-bar latency reporting; full multi-process root-tree `App` capture +
`eCommunications`/subprocess output isolation (`APP 2X` warning &
auto-isolation onto free virtual cables); and `Link group`-scoped PDC so
lookahead processors on one strip never delay independent strips.

## 0.1.10 (2026-12-01)

Pro-Q 4 parametric EQ upgrade (`ProEqVisual` + 16-band dynamic/Mid-Side DSP
with 9 shapes, slopes up to `96 dB/oct` Brickwall, `Clean / Subtle / Warm`
character modes, Auto Gain, Output Trim, Band Solo, A/B compare, and
Undo/Redo); full **Pro-Suite** dark-glass UI and DSP upgrade across all
remaining strip and bus processors (`Gate` hysteresis/SC HPF/lookahead, `Comp`
6 styles including Pro-C 3 style **`TTM` "To The Max"** 3-band upward+downward
multiband compression with `90 Hz / 2.5 kHz` crossovers and `0–200%` parallel
Mix, `De-esser` split/wideband + Listen audition, `Ducker` Hold envelope,
`Reverb` Brightness & wet HPF, `True-Peak Limiter` 4 styles + 1:1 Audition, and
`Denoise` presets); plus a header **`Simple`** toggle in every processor popup
to switch live back to the classic v0.1.9 knob UI.

## 0.1.9 (2026-12-01)

Real-time SSE2 stereo biquads, hybrid worker-pool spin-wait, silent-strip
quiescent fast-path, and wait-free `Soundboard` / `ReplayBuffer` rings;
interactive Soundboard waveform trim/fade/pitch editor & redesigned Soundboard
Browser 2.0 (quick category pills, live local filter, visual 8-pad Target
Dock); live post-EQ 2048-pt RTA overlay; `16/24-bit` FLAC multitrack & replay
recording with `~3.8 GB` WAV auto-split and low-disk guard; custom VST3/VST
plugin scan directories; foreground app/game auto-scene switching and portable
`.openmix` Rig Bundles; one-click `OpenMixASIO.dll` registration in Settings;
Phone Remote 2.0 UI with QR Pairing PIN auth; plus `AppCapture` / `ClockBridge`
xrun fixes, Pitch Correction toggle-button fix, and `REAR 180°` UTF-8 fix.

## 0.1.8 (2026-12-01)

`3D 7.1` Binaural surround mode on `VoicePad` (virtual 5.1/7.1 stage with
Woodworth spherical-head ITD, head-shadow ILD, `7.2 kHz` rear pinna concha
filtering, and `juce::dsp::Convolution` early HRIR externalization across desktop
and Phone Remote), system-wide global hotkeys for recalling `S1–S4` VoicePad
snapshots on any strip or bus, optional `OpenMixASIO.dll` COM auto-registration
in the Inno Setup installer, and status-bar audio device capsule layout polish.

## 0.1.7 (2026-12-01)

Built-in `Voice Changer` insert plugin (`openmix://voice-changer`: AM Radio,
Megaphone, Walkie-Talkie, Telephone, Intercom, Lo-Fi Bitcrush), `VoicePad`
snapshots (`S1–S4`) with smooth audio-thread glide automation, full built-in
and VST3 plugin-state persistence inside strip presets, phase-aligned `Mix`
knob and octave-jump damping on `Pitch Correction`, clickable `-1 dBTP` /
`SAFE` limiter badges on buses, Phone Remote upgrades (strip FX pills, VoicePad
snapshot glides, tabular numerals), removal of legacy OSC/MIDI remote control,
and Phase 7 shared-memory `OpenMixDriverABI` / `DriverBridge` + user-mode
`OpenMixASIO.dll` COM driver for DAWs.

## 0.1.6 (2026-11-30)

Built-in strip Reverb (`Rev`) and 4x-oversampled True-Peak Limiter (`Lim`),
built-in `Pitch Correction` insert plugin (`openmix://pitch-correction`:
FFT-accelerated YIN + epoch-tracked Catmull-Rom TD-PSOLA, retune speed,
humanizer, formant preserve/shift, transpose, vibrato, robot mode, 6 presets),
collapsible strip and bus sections fitting all 6 insert slots without scrolling,
6-tab Settings window with 16/24/32-bit float WAV recording and meter peak-hold
modes, embedded Inter + JetBrains Mono typography with Direct2D Smooth AA,
redesigned VoicePad popover and StatusBar, plus Routing Matrix and plugin
window reopen fixes.

## 0.1.5 (2026-11-30)

Pinned `Virtual Cable` strip on the left of the Inputs bank, `<none>` default
audio device selection on fresh startup and driver switches, Myinstants
soundboard browser redirect/pagination `404` fixes, clipped phone URL box fix in
Settings, and faster deduplicated/PCH CMake builds (`OPENMIX_ENABLE_LTO=OFF` by
default).

## 0.1.4 (2026-11-30)

In-app update downloader and silent installer/portable self-updater,
VoicePad on every output bus (`A1`–`A4`, `B1`–`B4`), upgraded phone remote
with live LAN URLs, scannable QR code, tabbed touch UI (Mixer, Sends & Pad,
Soundboard, Scenes), hardware-only preview routing fix, and removal of the
Media Player.

## 0.1.3 (2026-11-29)

Myinstants soundboard browser with local caching and monitor-safe preview,
default zero-IPC-latency in-process plugin hosting (with optional isolated
worker mode in Settings), multi-core parallel strip and bus-wave audio
workers, DSP/sinc/delay fast paths, lazy DeepFilterNet worker with 4-frame
lead, and background revision-cached session saving.

## 0.1.2 (2026-11-29)

Redesigned *Voice* pad mode (3-band constant-Q peaking EQ + low-passed
slapback echo) and persistent stacked *Voice*, *Color*, *Space* and *Pan*
modules across mode switches.

## 0.1.1 (2026-11-28)

Mix-minus for callers, automix for several mics, talkback, monitor dim /
mono / alt speakers, a true-peak limiter with true peak and correlation
in the analyser, per-strip sync delay, link groups, and scene fade time.

## 0.1.0: first release (2026-11-27)

OpenMix's first public release. There was no earlier release: `0.1.0`
is the version in `CMakeLists.txt`, tagged `v0.1.0`.

### Added

- **Core mixer:** up to 8 strips and 6 buses at runtime; per-app routing;
  multi-device I/O with drift-correcting resampling; a routing matrix with
  bus-to-bus feeds; undo / redo of mix changes.
- **Voice and strips:** RNNoise and DeepFilterNet 3 noise removal, gate, 8-band EQ, compressor,
  de-esser, ducking, voice pad; gain, HPF and LPF knobs on every strip;
  per-strip presets (in the strip menu); solo-safe; latency compensation
  with a per-strip readout.
- **Plugins:** VST3 (6 slots per strip/bus) with crash-safe loading and
  out-of-process audio rendering; a watchdog isolates crashes and stalls,
  with dry fallback. Editors remain in the app. VST2 opt-in only.
- **Meters and loudness:** RMS meters, K-weighted loudness normalisation,
  spectrum and LUFS per bus; status bar with engine CPU%.
- **Creator tools and control:** multitrack recorder, replay buffer,
  soundboard (32 pads, per-pad volume, colour and play mode), a docked
  media player for audio and video files (waveform, video picture) that any
  strip can use as its source, solo before or after the fader, scenes, global hotkeys, OSC / phone / WebSocket / MIDI
  remote, Stream Deck via OSC or WebSocket.
- **Interface:** a desk of narrow, identical columns with coloured name
  plates, send knobs and one aligned fader bay; a menu bar with a scene
  stepper that doubles as the title bar; light/dark themes, compact mode,
  Hardware / Virtual bus groups, custom bus names, a MON key for the
  monitor bus.

### Known limits

No virtual audio driver yet (use a virtual cable on a B bus); plugin editors
remain in the app process; the phone remote has no password.
Full list: [Troubleshooting & known limits](troubleshooting.md).
