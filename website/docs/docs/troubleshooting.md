# Troubleshooting & known limits

## Preflight check

Choose **Setup > Preflight check**, use the recording menu, or press
**Ctrl+K** and search for **Preflight**. You can also click **Preflight**
in Audio health. Each run takes a snapshot of the current mix.

![Preflight flags an offline output, an active solo and missing inputs while it checks recording storage.](../assets/preflight.png){ .desk-shot width="790" height="580" loading=lazy }

- **Blocked** means the main audio device is unavailable or a recording
  requirement failed. The recording folder check runs in the background.
  It checks write access and free space without creating a test file.
- **Review** points to something that might be intentional, such as a muted
  mic, solo, an app waiting for playback, a missing send or a bus turned down.
  A duplicate app warning requires evidence that Windows and OpenMix are
  sending the same app to the same live output.
- **OK** means the check found no issue. Confirm the intended destinations in
  **Signal paths** and check your meters before going live.

Nothing is reassigned or unmuted. Preflight leaves recording and playback
alone. Click **Run again** after a change, or **Audio overview** to return
to the graph.

## Audio health

Click **CPU** in the status bar, choose **Setup > Audio health**, or search
for **Audio Health Dashboard** with **Ctrl+K**. Keep it open while you change
buffer sizes or bypass a processor.

![Audio health overview with the memory reading, CPU graph and Export report button.](../assets/health.png){ .desk-shot width="790" height="580" loading=lazy }

- **Mixer CPU** measures how much of each audio block's time OpenMix uses.
  The line shows smoothed load. The bars show the busiest callback each second.
  At 100% the mixer has used the whole block. The chart covers the last 90
  seconds and marks dropouts in red. **Peak load** covers the last 10 seconds.
- **Device I/O latency** adds the input and output delays reported by the main
  driver. Check the strip's **LATENCY** menu for additional processing.
  A dash means a reading is unavailable. Late blocks exceeded the processing
  deadline. The 99.9th percentile estimates how long all but the slowest
  1 in 1,000 callbacks took.
- **Xruns** counts device dropouts and extra audio link dropouts separately.
  If the first count grows, try the next larger main buffer. If the second
  count grows, find the affected input or output in the table.
- **Write / read** shows block sizes in frames. **Buffer** gives the target
  delay for that connection. **Correction** shows the clock adjustment in
  parts per million. Small changes are normal. An underrun means data ran
  short and an overrun means it arrived faster than the buffer could hold.
- **Reset link counters** clears the extra connections' underrun and overrun
  counts. The graph and main device counters remain. Restarting audio starts
  a new timing history.

### Check recent dropouts

Open **Audio health > Events** after a click or gap. The newest entry is
first, with the local date, time and the name of the device or app. OpenMix
keeps up to 100 events for seven days on this computer. The list survives
a restart. It contains names and timing data only. No audio is saved here.

![A simulated Spotify underrun in the Events view while the main device is offline.](../assets/events.png){ .desk-shot width="790" height="580" loading=lazy }

- A device xrun concerns the main audio device. The entry lists its buffer
  size and sample rate.
- A link event names a particular app or device. Compare the buffer fill
  with its target and check the incoming and outgoing block sizes. Each
  second, OpenMix records the total and the buffer readings at the first
  underrun and first overrun on each link. A row marked **sampled** uses
  readings from the next health check. Main device counts come from the
  driver, which may report them later.
- For a Windows app, **last packet** tells you how long ago audio arrived
  when the gap began. **Last poll** tells you when OpenMix last checked
  Windows for audio. A 30 ms packet gap with a poll 2 ms ago suggests the
  capture thread was checking but received no new audio. If both readings
  are around 30 ms, check for a CPU spike or a delayed capture thread.
  These readings describe the first gap in the group.
- **Multiple links within 50 ms** means two separate connections reported a
  first gap within that time. If your browser and mic are both marked, compare
  their timestamps with the CPU graph. They might share a cause. The timing
  alone cannot tell you which device or process was responsible. Sampled
  readings and driver totals lack the timestamps needed for this check.
- A Windows packet discontinuity means Windows reported a break in the
  captured stream. It can happen even when the main device has no xruns.

**Clear history** removes the saved event list from this PC and leaves the
counters intact. The separate diagnostic log keeps its own entries.

### Find the cause of a silent strip

Right-click a strip or bus name and select **Why is this silent?** You can
also use the three-dot menu. On a strip, check each app for mute, missing
packets or a disconnected capture. Check the strip for a closed gate, a
lowered fader, a disabled send or routing protection. On a bus, check its
output, the strips feeding it and any upstream bus feeds. Solo can pause a
feed to your monitor bus.

![A focused signal check shows three apps and their sends on the Music strip.](../assets/silence.png){ .desk-shot width="790" height="580" loading=lazy }

Click **All signal paths** to see the rest of the mixer. You can also open
**Signal paths** in Audio health. Each row shows a source, its connection
state and the buses it feeds. A grouped strip has a row for each app.

![Signal paths shows Spotify connected, Discord idle and Chrome disconnected on a muted strip.](../assets/signal-paths.png){ .desk-shot width="790" height="580" loading=lazy }

- **Connected** means the connection is open. Check the row for muted apps,
  a muted strip, a lowered fader or a missing send. A signal below the gate
  threshold may be quiet even while the input is connected.
- **Idle** can mean an app is paused, an input has no signal or a bus is
  turned down. Play audio before changing your settings.
- **Recovering** means a stream is starting or has stopped responding.
- **Disconnected** means the device or capture is unavailable. Check the
  named device, or start playback in the app.

Check **Main device** first. If it is offline, select an output. A working
app capture still needs a working output for you to hear it.

### Recover one app

When Windows reports sound from an app but its capture stops delivering
packets, OpenMix checks for three consecutive stalls, about six seconds
in normal use. It opens a replacement in the background and keeps the
original if packets resume or the new capture fails. It waits at least a
minute before trying that app again. Other apps on the strip keep playing.

A paused app, a muted session, silent packets or a missing Windows level
meter cannot trigger this check on their own. See **Events** for the result.

If only Edge is clicking, open **Audio health > Restart capture** and choose
the browser from the list. OpenMix tries to open a replacement before
releasing the current capture. That app can pause briefly. Other apps on
the strip retain their captures, volumes and mute settings.

### Check memory and share a report

The graph shows OpenMix's private memory in MiB. OpenMix samples it once
a minute and shows the change over the last 15 minutes. If memory rises
at all three five-minute checkpoints by a total of at least 128 MiB and
25%, you'll see a warning in **Events**. Loading media or adding plugins
can explain an increase. Check whether the number keeps rising while the
mix stays the same.

Choose **Export report** to save a text file with device timing, anonymous
input and output counters, CPU, memory and recent event types. Times are
relative. The file excludes app, device and strip names, file paths, event
text and audio. Older events without a category appear as **other**.

Click **Copy diagnostics** to copy the current device and buffer size, timing
counters, connection states, routes and recent events. Review the device, app and strip
names before sharing. Nothing is sent automatically.

### Virtual microphone timing

When a virtual microphone and the main mixer use matching block periods
in low-latency mode, OpenMix checks whether two consecutive reads are
running low. It can then slow the read rate slightly within the existing
drift limit. This keeps the same buffer target. A device that stops
delivering audio can still cause a gap.

### Adaptive buffering

Open **Audio health** while you run a typical session. Repeated device dropouts,
late blocks or high CPU load can prompt a larger buffer. After about a minute
of clean audio with enough processing time to spare, you may see a smaller
size suggested for lower latency. A dropout on a secondary link alone does
not trigger a larger main buffer.

Click **Use … frames** between takes to apply the suggested size. The device
briefly restarts, so wait for a break in live audio. OpenMix only offers sizes
reported by the driver and disables the button during recording. If conditions
change, it checks again before switching.

## Lowering latency

Hover over **LATENCY** on a strip or **BUS FX** on a bus. The tooltip
lists the processing stages that add delay, including plug-ins and their
sandbox buffer. Strip alignment and sync appear separately. Click a strip's
readout for the source buffer, output paths and main device timing.
The processing total alone doesn't measure the full trip to your headphones.

- **Noise removal** is usually the biggest part. RNNoise adds 20 ms.
  DeepFilterNet 3 adds a constant 33 ms at 48 kHz with 128-sample buffers
  (up to 40 ms on larger buffers) with the low-latency model that **Download**
  gets; the older standard model adds 20 ms more.
- **Echo or a doubled voice with noise removal on** means your voice reaches
  the listener twice: for example Discord set to your raw mic while a game's
  voice chat uses OpenMix's output, or the other way round. Noise removal
  delays the processed copy, so the two stop lining up and sound like an echo.
  Set every app's microphone to OpenMix's output (or Windows' default, if
  that's OpenMix).
- **Direct monitoring** (three-dot strip menu) lets your headphones hear the
  mic before any processing, so you don't hear yourself late, while the
  stream and call still get the processed sound.
- **Pitch correction** adds about 27 ms in Low latency mode (43 ms in full
  range); it needs that much audio to find pitches down to 75 Hz.
- **Gate and compressor lookahead** add up to 10 ms each; set them to 0
  if you don't need them.
- **Device and app sources** go through a small sync buffer. Keep
  **Low-latency mode for extra devices & app capture** on in **Settings >
  Audio & Recording** (the default); the buffer
  settles at the smallest size your device handles without dropouts.
- Use small device buffers (ASIO, or `WASAPI Low-Lat`): the main device
  line in the breakdown shows its input, output and buffer delay.
- **Audio stutters or stops after selecting a small exclusive buffer.**
  Some devices accept the setting but deliver too few frames. OpenMix checks
  the stream at startup. If it stays slow, OpenMix retries with the device's
  default buffer and shows a message. This can briefly interrupt playback.
  It waits until recording stops before switching. If the problem continues,
  try shared mode or a larger buffer.
- **Windows shows playback but the mixer has stopped.** If OpenMix reports
  missing callbacks, press **Ctrl+R** to restart audio. To let OpenMix
  recover automatically, set **Auto restart audio engine** to **When the
  main device stops**. The automatic callback check waits until recording
  ends before reopening the device.
- **A second output device plays late** (laptop speakers on A2 behind
  headphones on an ASIO interface): answer **Use exclusive mode** when OpenMix
  asks, or open that bus's output menu and turn on **Exclusive mode**, the
  equivalent of VoiceMeeter's WDM driver. Shared mode
  adds Windows' mixer, the device's sound effects and a bigger sync buffer.

## Known limits (v1.0.13)

These limits apply to the [1.0.13 release](https://github.com/itzcaesar/OpenMix/releases/tag/v1.0.13).

- **No virtual audio driver of its own yet**, so apps that need a
  microphone input from OpenMix need a virtual cable (VB-Audio Virtual
  Cable or similar) on a B bus. A native driver is Phase 7 in the
  [roadmap](roadmap.md).
- By default, plugin audio runs in-process with zero extra IPC latency
  (catching NaN/Inf output and processing exceptions, though a native
  access violation in a buggy plugin's audio callback can still affect
  OpenMix). Switching on **Isolate plugin audio in separate worker
  processes (+latency)** in Settings moves insert audio to a child worker
  and recovers from crashes/stalls with latency-matched dry audio, at the
  cost of two device callback blocks of latency and an extra plugin
  instance in memory. Each chain starts its worker when you add the first
  plugin and stops it when you remove the last one. Plugin editors and state
  calls remain in OpenMix in both modes.
- **The phone / WebSocket remote uses unencrypted LAN HTTP:** enable the
  optional **6-digit Pairing PIN** in **Settings > Remote & Integrations** (the
  browser strips `?pin=` from the URL, exchanges it at `POST /api/auth` for a
  short-lived session token kept in `sessionStorage`, and revokes active tokens
  when the PIN changes; repeated wrong attempts from the same IP are
  rate-limited with `429 Too Many Requests`) when on shared Wi-Fi, and only
  enable the remote on networks you trust. (Cross-origin browser requests are
  always refused, and the firewall allow rule applies to Private and Domain
  networks only.)
- VST3 plugins have to start on the UI thread (a VST3 rule), so a slow
  plugin can pause the window briefly while it opens; its slot shows
  "Loading..." meanwhile.
- Global hotkeys use a keyboard hook that only listens. A game with
  strict anti-cheat could in principle object to any keyboard hook;
  Discord and OBS use the same mechanism. The hook runs on its own
  thread, so a busy OpenMix never slows typing in other apps.
- "App's own output" uses the same Windows setting as Settings > Sound >
  Volume mixer. The interface behind it is undocumented, so on an
  unusual Windows build it can report that it's unavailable.

## Common problems

### My microphone is missing in NVIDIA Gallery

With separate tracks enabled, Gallery may play only **System sounds**.
Check the **Microphone** track in an editor. If you put the mic on the
game bus too, the recording can contain your voice twice.
[Test both tracks and check the NVIDIA routing](nvidia.md#test-both-tracks).

### An audio setting failed

If a new device, channel selection, sample rate or buffer fails to open,
click **Restore previous** in Audio settings to retry the last working
setup. Reconnect the original interface first if necessary. Stop recording
before restoring. This option lasts for the current run of OpenMix.

### Audio stopped after sleep

After Windows wakes, OpenMix gives the devices a moment to reconnect.
Automatic WASAPI recovery scans for the saved device and opens a new stream
in the background. Changing the selected device while a retry is in progress
discards the outdated result. ASIO retains its driver-specific restart path.

It checks the app captures, inputs and outputs and can reopen the selected
main device if it has stopped. It leaves a running main device alone and
skips that restart during recording. If the device is still missing, reconnect
it or click **Choose audio device**.

### The status bar counts xruns

Hover the xruns count in the status bar. It splits the count into the main
device and each extra device, app capture or bus output ("links"), with a bus
output's sync buffer and block sizes. **Setup > Restart audio engine** resets
the count. `%APPDATA%\OpenMix\openmix.log` records changes to the reported
dropout count, with buffer timing and packet sizes. An unavailable main
device count means the driver did not supply a measurement.

A dropout notification names the main device or the affected app, input
or bus. Repeated gaps update the count on the same notification. Click
**View events** to inspect the affected sources. Repeat alerts for the same
source are limited to one per minute.
The notification waits for an active **Undo** action and expires if it
becomes stale. A link dropout alone doesn't call for a larger main buffer.

If the browser clicks, check its entry in **Audio Health** and note the time.
A browser underrun means the mixer ran out of captured samples. A separate
**Windows capture discontinuities** entry means Windows reported a break
between audio packets. The log groups these flags by app at the next check.
When an app runs low, OpenMix checks Windows more often. It plays late
packets in order and fades short gaps. During recovery even a partial packet
can play on the next callback. The temporary reserve for jitter shrinks
after stable playback. Audio that Windows never delivers cannot be fully
recovered.

Windows can flag a packet as silent, for example between voice chat
bursts. OpenMix plays out the last sound and lets silence continue without
raising the buffer target. Reconnecting one app on a shared strip leaves
the other apps playing.

For a virtual microphone such as B1 feeding VB-Audio Cable B, check the
output entry. Even when block sizes differ, OpenMix plays the available
samples and fades any gap. The log shows how many frames were missing
on the first affected callback. At 48 kHz, 48 frames equal 1 ms. A continuous
gap counts once, and a shortage of filter look-ahead alone does not count
as lost audio. With matching block durations the buffer target stays
unchanged after a short read.

- **Switching devices** briefly interrupts playback. OpenMix pauses link
  accounting while the main clock is stopped, discards the old audio and
  starts from the new driver's initial count. Gaps after playback resumes
  still count. Check **Events** if the count continues to rise.
- **A bus output into a Virtual Audio Cable keeps dropping out:** set VAC's
  **Ms per int** to 1, or move that bus to a VB-Audio cable (see
  [Setups & best practices](setups.md#where-to-get-cables)).
- **Device dropouts on the main device:** use a smaller buffer only if the
  device keeps up; otherwise go one size up.

### Crackling when input and output are different devices

If a notification warns about separate input and output clocks, click
**Audio settings** in the notification or click the device name at the
bottom right. Separate Windows devices can drift out of sync and cause clicks.

![A notification above the status bar explains how to route a separate microphone.](../assets/split-clocks.png){ .desk-shot width="700" height="126" loading=lazy }

For a USB mic and separate headphones, keep the headphones under **Output**,
set **Input** to **`<none>`** and choose the mic on a strip under
**Windows input device**. OpenMix then resamples the mic to follow the
output clock. If both use the same ASIO interface, choose that interface
under **Output** and select the mic channel on the strip under **Main device**.

### A plugin was skipped

Plugins are scanned in the background, each in its own process, so a
plugin that crashes while being scanned is skipped instead of taking
OpenMix down. A plugin that only takes too long to scan, or is still
being scanned when you quit, is not skipped: it is scanned again next
time. Try again from **Settings > Plugins > Retry skipped plugins**. The
crash-safe loading probe also skips a plugin that crashes while starting;
retry it the same way. A plugin that is only slow to start is not
skipped: OpenMix asks whether to load it anyway.

### A plugin outputs bad audio

A plugin that outputs invalid audio (NaN/Inf) or throws an exception is
stopped automatically and marked, instead of breaking the mix. Click
**Try again** in its menu to restart that slot.

### A plugin crashes or stalls while processing audio

When **Isolate plugin audio in separate worker processes (+latency)** is
enabled in Settings, OpenMix removes the active slot from the worker chain
and restarts the remaining inserts while using latency-matched dry audio
during recovery. If the slot remains marked after the worker recovers,
click **Try again** to reload it; if it faults again, leave it bypassed or
remove it.

### Restore a working mix

Open **Setup > Restore working session** and select a date and time.
OpenMix restarts to load that mix and keeps the current file as
`session-backup.xml`. Finish recording first.

OpenMix keeps up to five distinct snapshots from clean exits with the main
device running. A safe-mode exit after a plugin crash skips this backup.
**Setup > Session history** also keeps up to 20 timed autosaves while
you edit. These copies are independent.

### OpenMix could not read or save a session

OpenMix checks the staged file before replacing your session. A damaged
restore, a duplicate channel assignment or an unsupported file version can
prevent the restore. An empty pending file cannot reset your mixer.

If the main session is unreadable, look for `session-unreadable*.xml` in
`%APPDATA%\OpenMix`. OpenMix keeps a copy there. If the copy fails,
autosave pauses to protect the original. Check free space and folder
permissions, then restart. Choose **Setup > Restore working session**
to recover your previous mix.

### OpenMix crashed while a session was loading

The next start skips plugins and keeps a copy of the session in
`session-before-crash.xml`. Check the log and crash report in
`%APPDATA%\OpenMix` (**Settings > Updates & About > Open log folder**).

### An app's audio strip shows "(not running)"

The app quit. The strip reconnects when the app starts again.

### A device was unplugged

If the main device disappears, OpenMix goes offline and highlights
**Choose audio device**. It won't switch to the Windows default. Reconnect
your device and press **Ctrl+R** to restart audio, or click the highlighted
button to select another output.

Extra devices, app captures and loopbacks come back after unplugging,
stalls or Windows audio changes (checked every 2 seconds). If a device
does not come back, re-pick it in the strip or bus source/output menu.

## Reliability

- **Audio thread & workers:** no allocation, no blocking locks, no I/O;
  session autosave writes serialize on a background thread. Every UI change is
  an atomic, smoothed per sample, and `FTZ/DAZ` denormal flushing is permanently
  enabled on both the main callback and all worker threads. Strips and
  independent bus waves run in parallel on high-priority `"Pro Audio"` workers
  with zero-syscall Dekker wakeups + `_mm_pause()` spin-waiting across active
  Pro-Suite chains, VST3 inserts and denoisers, while silent strips and buses
  enter quiescent fast-paths with instant first-sample wake.
- **Safety limiter** on every bus protects ears, speakers and apps fed by
  virtual buses (with an 8-wide SSE2 non-finite guard and unity fast-scan).
- **NaN/Inf guard** on every plugin, and a last guard on every strip.
- **DC blocker** (5 Hz, 2-lane SSE2 stereo) on every input; click-free plugin
  bypass and enable.
- **Latency compensation:** strips assigned to the same **Link group** (`1–4`)
  that feed a shared active bus are automatically aligned to the slowest member
  (plugins and noise removal, keeping latency constant while bypassed), while
  unlinked game/app strips run without inheriting another strip's lookahead delay.
- **Reconnects by itself:** extra devices, app captures and loopbacks
  come back after unplugging, stalls or Windows audio changes.
- **Safe start:** if a plugin crashes OpenMix while a session loads, the
  next start skips plugins.
- **Core tests** (`ctest`, no JUCE needed): clock drift and jitter,
  resampling pitch, safety and true-peak limiters, stereo reverb, Voice Changer
  (all 6 radio/megaphone modes), `OpenMixDriverABI` ring wrapping / cursor
  clamping / stall-silence watchdog, NaN detection, DC blocker, filter
  stability, dynamics, denoiser latency at 44.1 and 48 kHz, the EBU loudness
  reference, RMS metering and loudness normalisation. App tests cover session
  loading (including old files, collapsed sections, and VoicePad snapshot/glide
  state), scenes, presets (with built-in plugin states), built-in Pitch
  Correction & Voice Changer editors, plugin slot moves, 16/24/32-bit float WAV
  recording, Routing Matrix rebuilds, phone remote commands, the soundboard and
  the hotkey thread. Both run in CI on every push.
