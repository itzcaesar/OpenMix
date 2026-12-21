# Validating changes to OpenMix

Use a Windows x64 Release build. Run the following commands in PowerShell from
the repository root after configuring CMake and building the app.

```powershell
cmake --build build --config Release --target OpenMix OpenMixAppTests OpenMixCoreTests OpenMixAsioTests OpenMixPerformance
ctest --test-dir build -C Release --output-on-failure
node --test streamdeck/test/plugin.test.js
./build/OpenMixPerformance_artefacts/Release/OpenMixPerformance.exe
```

The app tests, performance probe and UI snapshots use temporary profiles and
private driver mappings. Remote fixtures listen on ephemeral loopback ports.
The app tests disable system hotkeys. Verify actual keyboard hooks separately.
The Deck tests print a skip when the Release test server is missing locally
and fail if it is missing in CI.

## Reading the measurements

Use `--quick` for the capture, insert and playlist probes alone. The default
run also measures offline mixer calls at 48 kHz. Keep the raw output from
several runs on the same hardware. Compare the same channels, enabled effects
and block sizes. Callback times are in microseconds. Count misses against the
actual period, about 1,333 µs at 64 frames and 2,667 µs at 128 frames.

For a short-block investigation, run the following from the repository root.
Run timing comparisons one at a time on the same power profile.

```powershell
$probe = "./build/OpenMixPerformance_artefacts/Release/OpenMixPerformance.exe"
& $probe --compare
& $probe --compare --reverse
& $probe --compare --128 --audio-thread
& $probe --matrix
& $probe --matrix --audio-thread
& $probe --soak
```

- `--compare` renders identical mixes at 64 frames (128 with `--128`, 256 with `--256`; 44.1 kHz with `--44100`) using the old worker threshold
  (`reference=1`) and the current policy (`reference=0`). Reverse the order
  for the second run. The one-processed-strip case uses no workers in either
  mode and serves as a control. App tests compare the actual sample streams.
- `--matrix` covers 44.1 and 48 kHz, 64/128/256 frames and three loads.
  Both commands accept `--audio-thread` to use a private high-resolution
  timer and the Pro Audio MMCSS class during the timed loop. Normal paced
  tests spin on the clock. Neither mode measures device I/O.
- `over` counts callback runtimes longer than a period. `slip` measures
  how late a paced call began. `late` includes calls whose start delay plus
  runtime exceeded one period. `skipped` counts subsequent slots that
  elapsed before completion. A single stall can cost multiple slots.
  `workers` counts wake requests, `wait` measures caller time finishing
  worker synchronization and `parks` counts entries into the blocking path.
  Cycle counts cover the calling thread only. They cannot identify which
  other thread, driver or interrupt delayed execution.
- `--soak` processes 1,350,000 blocks of 64 frames per mix at 48 kHz.
  This covers 30 minutes of audio per mix at maximum render speed. Keep
  the separate 30-minute wall-clock device test below.
- `OpenMixAsioTests` exercises the driver code on a private named mapping
  without COM registration. It verifies increasing host timestamps, sample
  position increments and median cadence for all six rate/size pairs.

The library test warms its metadata cache and reports five-trial medians.
The full run adds 100 trials with 3,000 tracks for p95 and p99.
Session timing ends when work is queued. The probe waits for disk completion
outside that interval. The WebSocket stress test reports loopback command to
state delivery. Check physical latency and fader paint time separately.

## Live Windows audio checks

Use a spare, idle output. Exclusive tests take control of the named device
for the duration of the run. They can interrupt other apps. The probe opens
no input channels, sends silence to the speakers and discards its synthetic
signal in memory. It uses a temporary profile and a private instance of the
OpenMix ASIO driver. No driver registration is needed.

```powershell
$probe = './build/OpenMixPerformance_artefacts/Release/OpenMixPerformance.exe'
$output = 'Exact output name from Windows'
# Arguments are mode, output, rate, WASAPI frames, ASIO frames and seconds.
& $probe --device shared $output 48000 480 64 30
& $probe --device exclusive $output 48000 256 64 15
& $probe --device asio $output 48000 480 64 1800
& $probe --device asio-exclusive $output 44100 480 64 30
& $probe --device recover-callback $output 48000 480 64 10
& $probe --device recover-main $output 48000 256 64 10
& $probe --device recover-bus $output 44100 480 64 10
```

- `shared` and `exclusive` run eight processed strips and eight buses from the
  WASAPI callback. A separate ASIO host reads all eight capture channels.
  Compare requested and actual device sizes. The ASIO size is independent.
- `asio` and `asio-exclusive` run the same mixer on the ASIO host callback
  and feed a stereo clock bridge drained by the real WASAPI output. These
  modes can exercise a 64-frame mixer on a device with a larger period.
- `recover-callback` deliberately replaces the mixer's callback with a silent
  one on the shared device after two seconds. The device should still report
  playback. Check that the callback watchdog detects the stalled mixer, then
  verify that reopening restores the delivered frame rate. Normal live runs
  report a failure if the WASAPI callback stops for 1.5 seconds.
- `recover-main` and `recover-bus` exercise startup recovery. Check the
  delivered rate before and after retry. The bus chooses its own period.
  Both modes ignore the ASIO size and need time to settle after reopening.
- `over` counts callback work longer than one nominal period. A gap exceeds
  1.5 periods between starts. A burst is shorter than half a period. A
  migrated gap ended on another logical processor in the same processor
  group. These counters alone cannot identify the cause of a stall.
  `missingASIO` counts blocks with a completely silent capture channel.
  Check bridge underruns, overruns and empty reads after startup separately.
  These are software signal checks. Physical round-trip latency and the
  quality of sound at the connector require a loopback rig.

## Before a release

- **Audio** — On an isolated rig, compare physical loopback at 44.1 and 48 kHz
  with 64, 128 and 256 frames where supported. Cover ASIO, shared WASAPI and
  exclusive WASAPI. Record driver latency, measured round trip, p99.9, maximum,
  callback overruns, device underruns and rejected recording frames. Run each
  representative mix for at least 30 minutes under load. Include device
  reconnects, rate changes, real VST3 plugins, sandbox operation and denoising.
- **Routing** — Test direct and chained feeds, virtual buses in borrowed slots,
  B1–B4 DAW sends and both ASIO returns. Check mismatched rates, mute and
  solo. Verify that protected music and preview audio reach the monitor and
  stay out of the bus files. The separate Mix file includes media.
- **Recovery** — Use a disposable recording volume to test low space, long WAV
  splits, partial replay exports and interrupted writes. Reopen each stem and
  compare the signal and duration. Check older sessions, malformed backups
  and edits made while an autosave is in flight.
- **Desk** — Use `OpenMix.exe --ui-snapshot <empty-folder>` for offscreen
  comparisons. Append `--scale-matrix` for long names and both folded
  and expanded desks at four scales. On Windows, verify window transitions,
  keyboard-only setup, processor controls, high contrast and Narrator in both themes at
  100%, 125%, 150% and 200% scaling. Test exclusive access denied and unplug
  during a device change. Confirm the displayed output matches what is heard.
- **Remote** — Test a phone and Deck together during playback and autosave with
  a large library. Include a stalled client, PIN changes, reconnects, rapid
  dial turns, simultaneous holds, page changes, cancelled pointers, and both
  successful and failed replay saves. Measure input-to-paint p95 and p99.
- **Packaging** — Check the [signing list](SIGNING.md), ZIP contents, installer,
  Deck manifest and all three SHA-256 entries. Use a disposable Windows VM for
  machine and per-user installs, upgrades and removal. Test opt-in driver
  registration, cancelled UAC, a second installation taking ownership and a
  silent uninstall. Per-user silent removal skips elevation. Verify that user
  sessions survive and that the remaining installation still works.
- **Documentation** — Run `mkdocs build --strict` with Material installed.
  Check local links, screenshots, release references and both narrow and
  desktop layouts before publishing.
