# Strips & voice processing

Up to 8 regular input strips (added with **+ Strip** / **Mixer > Add strip**),
plus a dedicated **Virtual Cable** strip pinned on the left for a virtual-cable
input (Workaround #1 until OpenMix can afford EV driver signing in
[Phase 7](roadmap.md); hide or restore it under **Mixer > Virtual Cable
strip**). Every strip is the same narrow
column, top to bottom in the order the audio flows: INPUT, PROCESSING,
INSERT, SENDS, the **Voice pad** button, then the fader bay with the name
plate at the bottom. Click any section header (**INPUT**, **PROCESSING**,
**INSERT**, **SENDS**) to collapse or expand it on that strip (**Alt+click**
toggles every column at once, or use **View > Console sections**); when a
section is collapsed, an amber dot on its right marks that processing,
inserts or sends inside it are active.

## 1. Input

The row at the top shows **INPUT n** and the strip's three-dot menu:
rename, colour, mono, invert polarity, solo-safe, strip presets and remove.

Under it, the **source** picker:

- **Main device:** one channel (spread to stereo) or a **stereo pair**.
- **Windows input device:** any other mic or capture device, alongside
  the main device.
- **Application audio:** one app's sound, using Windows' per-process
  loopback. If the app isn't playing or quits, the picker says
  "(not running)" and the strip reconnects when it starts again.
  **App's own output** (in the same menu) moves the app's direct sound to
  a device you don't listen to, so you only hear it through OpenMix; it
  goes back to normal when the strip's source changes or OpenMix quits.
- **Windows output (loopback):** everything one output device plays,
  without a virtual cable. Devices OpenMix itself plays into are greyed
  out, because capturing them would feed the sound back into itself.

A source that is missing (unplugged, not running) gets a red edge on the
picker and says why, never colour alone.

Then three knobs:

- **GAIN:** -24 to +24 dB. Double-click or Home for 0 dB.
- **HPF:** a high-pass filter from 20 Hz to 1 kHz. All the way left is
  off. Use it to cut rumble and desk thumps (80 to 120 Hz suits most voices).
- **LPF:** a low-pass filter from 1 kHz to 20 kHz. All the way right is off.

The value under each knob shows the setting, or "off". The knob's ring is
green while it does something and grey while it is off. The filters sit
before the EQ and switch on and off without clicks; the EQ panel has the
same controls.

**Ø** inverts the polarity, **MONO** sums the strip to mono.

!!! note "Coming from VoiceMeeter Virtual Inputs?"
    Instead of separate driver-backed "Virtual Inputs" (`Voicemeeter Input`,
    `Voicemeeter AUX Input`), any OpenMix strip can pull **Application
    audio** or **Windows output (loopback)** directly in
    user mode. Windows 10 2004 and later support per-process and device
    loopback natively, so no virtual driver is needed for inputs. See
    [Windows and audio setup](getting-started.md#windows-and-audio-setup)
    for which Windows default output device to pick.

## 2. Processing

Eight keys in two columns (`NR`, `Gate`, `EQ`, `Comp`, `DS`, `Duck`, `Rev`,
`Lim`), amber while on. Click a key for its settings; Space switches it on or
off without opening the panel.

- **NR** noise removal offers two choices. **RNNoise** is lightweight and
  adds about 20 ms at 48 kHz; other sample rates add about 1 ms for
  resampling. **DeepFilterNet 3** is higher quality, uses more CPU and runs
  on a background thread started on demand with a 40 ms (4-frame) worker lead
  plus model lookahead. Other strips are delayed to match. Its model is
  not bundled: use **Download** in the NR panel for the verified official
  model, or **Install...** to import a local archive. OpenMix stores it in
  `%APPDATA%\OpenMix\Models`.
- **Gate** turns the strip down while it's quiet. Set Attack (0.1–100 ms),
  Hold (0–500 ms), and Release (10–1000 ms) to control how it opens and
  closes around speech. **Comp** evens out loud
  and quiet parts; its panel lets you set Threshold, Ratio, Knee, Attack
  and Release. Knee ranges from 0 to 18 dB, Attack from 0.1 to 100 ms,
  and Release from 10 to 1000 ms. **DS** softens harsh S sounds. **Duck**
  lowers this strip while another strip has signal (music under your voice).
- **Rev** adds a stereo Freeverb-derived room reverb after inserts and the
  voice pad (so pitch correction and dynamics track your dry voice cleanly).
  Controls: **Room** (`0–100%`), **Damping** (`0–100%`), **Pre-delay**
  (`0–100 ms`), **Width** (`0–100%`) and **Mix** (`0–100%`).
- **Lim** is a per-strip 4x-oversampled lookahead true-peak limiter (`48`
  samples / `1 ms` @ `48 kHz` latency, compensated across strips) with
  **Drive** (`0..24 dB`), **Ceiling** (`-24..-0.1 dBTP`) and **Release**
  (`10..500 ms`).
- In the **DS** panel, set the detector between 2.5 and 12 kHz to suit the
  voice; its high-shelf cut follows just below that frequency.
- Gate, compressor, de-esser, ducking and strip limiter show a gain-reduction
  meter in their panel.

### The EQ

Eight bands, on every strip and bus: a low shelf (**LS**), six bells
(**2** to **7**) and a high shelf (**HS**), each up to +/-15 dB.

- Pick a band with its key under the graph, or click its point on the
  curve. **GAIN**, **FREQ** and **Q** then edit that band. Q is the width
  of a bell (higher is narrower); shelves have a fixed slope, so Q is off
  for them.
- Drag a point on the curve to set its frequency and gain; scroll over it
  to change its width. Double-click a point to reset that band.
- Bands at 0 dB do nothing and cost nothing. The faint line shows what
  the selected band alone does; the solid line is the whole EQ. While the EQ
  popover is open on an active strip or bus, a live 2048-point post-EQ **RTA
  spectrum** overlay renders behind the curve at zero cost when closed.
- Stereo biquads run vectorized with SSE2 SIMD, and strips whose input stays
  completely silent automatically enter a quiescent fast-path while keeping
  their reported plugin/NR latency constant.
- On strips the panel also holds the HPF and LPF.
- Sessions and presets from the 3-band EQ open in bands LS, 4 and HS and
  sound the same.

## 3. Insert

Up to 6 built-in or VST3 plugins (including OpenMix's built-in **Pitch
Correction** and **Voice Changer**), all visible in the rack without scrolling.
See [Plugins](plugins.md).

## 4. Sends

One row per active bus: a key with the bus's name and a level knob.

- The key switches the send on or off (amber when on).
- The knob sets the send level (-inf to +12 dB); double-click or Home for
  0 dB. Its ring is grey while the send is off.
- Right-click the key (or press M on it) for **pre-fader**: the send then
  ignores the strip fader, for example a separate mix for a call. A
  pre-fader send shows "P" after the bus name.
- Keys show the bus's own name, so a renamed bus reads correctly here.

## 5. Voice pad

**Voice pad** opens the strip's `324x420` XY pad popover with live X/Y
parameter readouts, **Reset** (resets the current mode), **Reset all**
(resets all five modes), and four **Snapshot (`S1`–`S4`) + Glide** slots.
Double-click or Home on the surface also resets the active puck. *Voice*,
*Color*, *Space*, *Pan* and *3D 7.1* keep independent DSP state and run
persistently in series across mode switches (lit dots on the mode buttons show
which modules are active; strip reset resets all five).

- *Voice*: X = 3-band constant-Q EQ tone tilt from Lo (full) to Hi (bright).
  Y = the lower half boosts high-end brightness/presence (`10 kHz`), and the
  upper half adds a mono-summed low-passed slapback echo (`20–40 ms`).
- *Pan*: X = constant-power pan, Y = stereo width (100 to 200%).
- *Color*: corners Warm, Bright, Radio and Close; the puck blends them.
- *Space*: X = pan, Y = distance (quieter, darker, with early reflections).
- *3D 7.1 (Binaural)*: places the source anywhere on a virtual 5.1/7.1 surround
  stage (`Front L/C/R` at the bottom, `Side L/R` in the middle, `Rear L/180°/R`
  at the top) rendered over headphones with Woodworth spherical-head ITD,
  head-shadow ILD, front/rear pinna concha filtering, and HRTF early-stage
  convolution (`juce::dsp::Convolution`).
- *Snapshots, Glide & Global Hotkeys:* Click any empty `S1`–`S4` button to save
  all five pad modes at once (`Shift+click` or right-click to overwrite or
  clear). Click a saved snapshot—or bind a system-wide key in **Settings >
  General > Hotkeys** (*Recall Voice Pad snapshot*)—to recall it from any game
  or app; picking **Instant**, `0.25 s`, `0.5 s`, `1.0 s`, `2.0 s`, or `4.0 s`
  in the Glide selector eases every active pad axis smoothly on the audio
  thread.

## 6. Fader bay

Every strip and bus anchors its bottom keys, latency readout and coloured name
plate along the same horizontal line across the desk, while the fader bay rises
dynamically to fill any vertical space freed by collapsed sections or shorter
insert chains.

- **Fader** (-inf to +12 dB) with its value above, and the **meter**
  (peak ladder, RMS bar, held peak above it with configurable hold ballistics in
  **Settings > Console & UI**; click the meter to reset the clip light).
- **M** mutes the strip (red). **S** solos it (yellow) on the **monitor
  bus**, the bus with **MON** lit. **SAFE** (solo-safe) keeps the strip
  playing on the monitor bus while another strip is soloed. Stream and
  call buses are never affected by solo. Solo listens after the fader
  (AFL) by default; **Mixer > Solo before the fader (PFL)** makes it
  listen before the fader, so you can check a strip that is faded down.
- **LATENCY** shows this strip's own processing delay (noise removal plus
  plugins). Every strip is delayed to match the slowest one, so sends
  stay aligned.
- The **name plate** along the bottom, in the strip's colour. Double-click
  it, or press Enter or F2, to rename.

## Strip presets

Save the strip's sound under a name and recall it from the three-dot menu,
on this strip or any other. A preset carries gain, fader, filters,
processing, inserts (including plugin settings blobs for built-in and VST3
inserts), sends, and the voice pad (all five modes plus saved `S1`–`S4`
snapshots and glide time), never the name, source, mute or solo state. If a
preset's plugins are missing on recall (or are on the crash skip list), those
slots are skipped and you are told how many. Plugin windows open on the strip
close first, and a preset never makes a strip duck under itself.

## Icon

**Icon** in the three-dot menu puts a small icon (mic, headphones, music,
game, chat and more) on the strip's name plate.

## Copy and paste a strip

**Copy strip** and **Paste strip** in the three-dot menu copy a whole
strip onto another: the name, colour, levels, processing, voice pad,
sends and plugins with their settings. The source, mute and solo stay as
they are.

## Sync delay

**Sync delay...** in the three-dot menu delays the strip by 0 to 1000 ms,
for example to line a mic up with a webcam or capture card that runs
behind it. It adds to the plugin latency alignment, so strips that meet on
a bus stay in time.

## Automix

Switch on **Automix** on every mic of a podcast or panel. The automix mics
share one level between them: the mic someone talks into stays near 0 dB
and the others drop (to -60 dB at most), so their room noise and bleed
don't pile up. With nobody talking, they share the level evenly, so the
noise floor stays the same however many mics are open. A muted mic leaves
the group. It works after the strip's processing and before its mute and
fader, like ducking.

## Link groups

**Link group** puts the strip in group 1 to 4. Moving the fader of any
strip in a group moves the others by the same amount, so their balance
stays the same, and muting one mutes them all. Faders moved over the phone
remote move only their own strip.

## Mix-minus for a caller

A caller (Discord, a phone line) should hear everyone but themselves. In
the caller's strip menu, **Make a mix-minus for this caller on** and pick
the bus that goes back to them: every other strip is sent to that bus, the
caller isn't, and any bus feed into it is switched off (a feed would carry
the caller back). The send keys show the result; strips added later need
their key for that bus turned on.

## Talkback

**Talkback mic** in a strip's menu makes it the talkback mic, and a
**Talk** button appears in the header. In each bus's menu, **Talkback goes
to this bus** picks who hears it (the guests' headphones, say). While you
hold Talk (or the Talkback hotkey), the mic is heard on those buses at
full level, before its mute and fader, so you can mute it on the stream
and still talk to the guests.

## Working on several strips

- Click a strip (its name plate or any empty part) to select it.
  **Shift+click** selects a range, **Ctrl+click** adds or removes one,
  and clicking the desk clears the selection.
- A change on a selected strip happens on all of them: faders and gain
  move by the same amount, and keys, filters and send levels take the
  same setting. **Paste strip** pastes onto every selected strip.
- Drag from one strip's **M**, **S** or **SAFE** across the others to
  set them all the same way.

**Signal path:** gain, polarity/mono, DC blocker, noise removal, gate,
HPF/LPF, EQ, compressor, de-esser, inserts, voice pad, reverb, strip true-peak
limiter, ducking and automix, latency alignment and sync delay, mute, fader,
sends.
