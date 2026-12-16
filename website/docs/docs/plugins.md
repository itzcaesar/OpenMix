# Plugins

Every input strip and output bus has a 6-slot **INSERT** rack where all 6 slots
fit visibly without scrolling. Click **INSERT** to collapse the rack when not
editing (an amber dot marks active slots while collapsed).

## Built-in Pitch Correction & Voice Changer

OpenMix lists its built-in inserts at the top of **+ Add plugin** on every
strip and bus. They use the same bypass
crossfade, wet/dry mix, A/B compare, presets, strip-preset state saving, and
automatic latency compensation as VST3 inserts.

### Pitch Correction (`openmix://pitch-correction`)

- **Pitch & synthesis engine:** FFT-accelerated YIN pitch detection (cumulative
  mean normalized difference thresholding, parabolic sub-sample lag
  interpolation, 3-frame median outlier rejection, octave/subharmonic jump
  damping, and high-frequency sibilance / breath gating) paired with
  epoch-tracked Catmull-Rom normalized TD-PSOLA synthesis and 16-cent note
  hysteresis.
- **Scale & note mask:** choose **Key** (`C` through `B`), **Scale**
  (*Chromatic*, *Major*, *Natural Minor*, *Harmonic Minor*, *Pentatonic Major*,
  *Pentatonic Minor*, *Blues*, *Dorian*, or *Custom*), and toggle individual
  notes (`C`–`B`) in the 12-key mask.
- **Controls:** **Retune Speed** (`0–400 ms`, `0 ms` = hard snap),
  **Amount** (`0–100%`), **Humanize** (`0–100%`, relaxes correction on
  sustained notes while catching note entries), **Formant Preserve** toggle,
  **Formant Shift** (`-12..+12` semitones), **Mix** (`0–100%`,
  latency-aligned dry/wet blend), **Transpose** (`-12..+12` semitones),
  **Vibrato Depth** (`0–100%`) & **Rate** (`0.5–12 Hz`), **Robot** mode
  (locks vocals onto the selected root note), and **A4 Ref** (`415–465 Hz`).
- **Tracking range:** **Low-latency** (`~26.7 ms` at `48 kHz`, tracks down to
  `75 Hz`) for live speaking/singing, or **Full-range** (`~42.7 ms`, tracks
  down to `48 Hz`) for bass voices.
- **Presets & meter:** 6 built-in presets (*Natural Vocal*, *Hard Auto-Tune*,
  *Subtle Polish*, *Robot Monotone*, *Deep Voice (-4 st)*, *High Voice (+5 st)*)
  plus a live detected note, target note and `-100..+100` cents tuning meter in
  its `540x420` editor.

### Voice Changer (`openmix://voice-changer`)

A dedicated zero-latency radio, megaphone, and lo-fi voice changer with six
voicings (*AM Radio*, *Megaphone*, *Walkie-Talkie*, *Telephone*, *Intercom*,
and *Lo-Fi Bitcrush*), asymmetrical tube/horn saturation, resonant passband
shaping, optional static carrier floor, sample-rate/bit-depth grit, and seven
controls (**Drive**, **Tone**, **Band**, **Grit**, **Static**, **Mix**,
**Output**), plus six built-in presets (*AM Broadcast*, *Bullhorn*, *Comms
Walkie*, *Classic Phone*, *Studio Intercom*, *8-Bit Lo-Fi*) in its `460x310`
editor.

## Analog Saturation

Choose **INSERT > + Add plugin > Analog Saturation** on a strip or bus.
Try **Tube** for asymmetric clipping, **Tape** for softer highs or **Console**
for a gentler knee. Raise **Drive** to push the signal harder. Turn **Tone**
down for a darker sound or up for more brightness. Blend the effect with
**Mix** and adjust **Output** to match the level you hear with bypass on.
The insert settings are saved with the session.

## VST3 plugins

"+ Add plugin" lists the VST3 plugins found across all configured scan
locations (**Settings > Plugins**, or **Setup > Plugin scan folders...**). By
default OpenMix scans the standard Windows VST3 locations
(`C:\Program Files\Common Files\VST3`, `%LOCALAPPDATA%\Programs\Common\VST3`,
and `VST3_PATH`), and you can add custom folders at any time by:

- clicking **Add folder...**, typing/pasting a folder path, or dragging and
  dropping folders directly onto the **Plugin Scanner & Search Locations** list
  in **Settings > Plugins**; or
- choosing **Add & scan custom folder...** right from any strip or bus's
  `+ Add plugin` menu.

Plugins are grouped by maker when there are many and scanned in the background,
each in its own process, so a plugin that crashes while being scanned is skipped
instead of taking OpenMix down (**Settings > Plugins > Retry skipped plugins**
tries them again). A plugin that only takes too long, or is still being scanned
when you quit, is scanned again next time instead.

- Click a plugin to open its window; its lamp bypasses it (with a short
  crossfade, and its latency kept so timing doesn't jump).
- Drag a plugin up or down to reorder the chain (or Alt+Up/Down).
- The dots menu: **Wet/dry mix** (the dry signal is delayed to match the
  plugin's latency), **A/B compare** (two settings to switch between; the
  row shows "(B)" while you hear B), save or load a **preset**
  (`.omxpreset`), replace, remove.
- A plugin that outputs invalid audio (NaN/Inf) or throws an exception is
  stopped automatically and marked, instead of breaking the mix. **Try again**
  in its menu restarts it.

## Crash-safe loading

**Crash-safe loading** (on by default, Settings: *Probe plugins in a separate
process before loading them*): before a plugin is loaded into the mixer, it
is started in a separate test process: created, prepared and run through one
silent block. A plugin that crashes there is skipped and put on the skip list
instead of taking OpenMix down (Settings > Retry skipped plugins tries it
again). A plugin that is only slow to start (over 30 s, for example a licence
window) is not skipped: you're asked whether to load it anyway. If the test
process itself can't run, the plugin loads as normal.

## In-process vs isolated audio rendering

By default, plugin chains run **in-process** on OpenMix's real-time audio
workers with **zero extra buffer latency** beyond what each plugin itself
reports, while active strips and buses with inserts run in parallel across
CPU cores. Each slot still catches processing exceptions and NaN/Inf output,
disabling a faulty slot automatically while keeping the rest of the mix alive.

If you use an unstable plugin that can hard-crash inside audio processing,
enable **Isolate plugin audio in separate worker processes (+latency)** in
Settings:

- Each insert chain is rendered by a duplicate plugin instance in a child
  process while the existing instance stays in OpenMix for the plugin window,
  session state and presets; dirty parameter changes are synced to the worker.
- The audio callback exchanges blocks through shared memory without blocking.
  If the worker crashes or stalls, OpenMix marks the active slot, restarts the
  worker without it, and switches to latency-matched dry audio while it
  recovers. Click **Try again** from the slot menu to retry a faulted slot.
- Isolated mode adds **two device callback blocks** of latency to chains that
  contain inserts and keeps a second plugin instance in memory. Plugin editor
  windows and state calls remain in OpenMix in both modes. See
  [Known limits](troubleshooting.md).

## VST2 plugins (opt-in, local build only)

VST2 hosting is **off by default** and is not in the released builds.
JUCE 9 still contains the VST2 host code, but it needs `aeffect.h` /
`aeffectx.h` from the VST2 SDK, which JUCE no longer bundles, and
Steinberg stopped issuing new VST2 licences in October 2018, so a new
developer cannot legally distribute a VST2 host. Only enable this if you
already hold a VST2 licence and SDK. The SDK is never committed to this
repo, never fetched by CMake, and CI builds with VST2 off.

To build with it, from a Developer PowerShell for VS 2026:

```powershell
cmake --preset vs2026 -DOPENMIX_ENABLE_VST2=ON -DVST2_SDK_DIR="C:/SDKs/vstsdk2.4"
cmake --build --preset release
```

`VST2_SDK_DIR` must be the SDK folder containing
`pluginterfaces/vst2.x/aeffect.h` (from
`vstsdk3610_11_06_2018_build_37` or older). With it on, OpenMix also
scans the usual VST2 locations (`C:\Program Files\Steinberg\VstPlugins`,
`C:\Program Files\VstPlugins`, and the `VST_PATH` environment variable)
for `.dll` plugins, in the same crash-safe child process as VST3. VST2
plugins then appear in "+ Add plugin" alongside VST3 ones and use the
same slots, bypass, wet/dry, presets and latency compensation. Session
files already store the plugin's format, so a session saved with a VST2
plugin loads it back when built with VST2 on; that slot is empty on a
default (VST2-off) build.
