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

## Built-in controls

Open **View > Built-in controls**. Use the **All strips** and **All buses**
columns independently. For example, hide the compressor on every input and
keep it on your output buses. Click **Mixed** to show that control everywhere
in the column, then click **Shown** to hide it everywhere. **Show all** and
**Hide all** affect only that column. New channels inherit desk-wide choices.

Right-click an effect key or **Voice pad** and choose **Hide on this strip**
or **Hide on every strip**. With the key focused, **M** or **Shift+Enter**
opens the same menu. Left-click opens the editor. Right-click the **Processing**
header to hide the whole section.

To bring a key back, click **Undo** or open the three-dot menu and choose
**Show on this strip > Built-in controls**. Changes in that submenu also
apply to the other unlocked strips in your selection. The three-dot menu
stays available when every key is hidden.

These settings change visibility only. A hidden gate still acts on the mic.
Hiding the **Voice pad button** also leaves its processing alone. The separate
**Voice pad (off bypasses it)** switch still turns the effect on or off.
Sessions and desk layouts save your choices. Whole sections can still be
hidden or collapsed independently.

## 1. Input

The row at the top shows **IN n** and the strip's three-dot menu:
rename, colour, mono, invert polarity, solo-safe, strip presets and remove.

Under it, the **source** picker:

- **Main device:** one channel (spread to stereo) or a **stereo pair**. With
  an ASIO interface as the main device, its inputs are listed here under
  the driver's name (for example **Main device: Focusrite USB ASIO**). This is
  OpenMix's version of VoiceMeeter's ASIO patch: pick the mic's input here
  instead of a Windows input device for the lowest latency. Turn inputs on or
  off under **Input channels** in **Setup > Audio device**.
- **ASIO returns from DAW** lets you choose **OpenMix In 1** or **OpenMix In 2**
  for a stereo return from a DAW using OpenMix ASIO. Set the DAW and mixer to
  the same sample rate. If the rate changes, check both applications before
  resuming playback. Keep the return off any bus routed back into its DAW input
  to avoid feedback.
- **Windows input device:** any other mic or capture device, alongside
  the main device (opened with `IAudioClient3` low-latency WASAPI and a tight
  `~3.3–5 ms` `ClockBridge` by default for 2.4 GHz wireless and USB mics).
- **Mix Windows apps** lets you [group several apps](#mix-windows-apps) on
  this strip with individual levels and mute buttons.
- **Application audio** lets you replace the input with a single app or
  **All desktop audio (except OpenMix - no cable needed)**.
- **Windows output (loopback):** everything one output device plays,
  without a virtual cable. Devices OpenMix itself plays into are greyed
  out, because capturing them would feed the sound back into itself.

The picker shows **WAIT** if every assigned app is closed. An unplugged
device gets a red edge and a message explaining the problem.

Then four knobs (wrapped 2×2 on narrow or folded strips):

- **GAIN:** -24 to +24 dB. Double-click or Home for 0 dB.
- **HPF:** a high-pass filter from 20 Hz to 1 kHz. All the way left is
  off. Use it to cut rumble and desk thumps (80 to 120 Hz suits most voices).
- **LPF:** a low-pass filter from 1 kHz to 20 kHz. All the way right is off.
- **PAN:** supports **Stereo Pan (Dual)** mode with two draggable white `L` /
  `R` endpoint dots (drag each dot directly around the ring, or click the `PAN`
  readout for separate **Left** and **Right** sliders) and **Balance** mode
  synced with the Voice Pad's *Pan* axis, plus selectable `-3`, `-4.5` and
  `-6 dB` pan laws via right-click (swap L/R, collapse to mono, reset, or type
  exact values). Each bus send also has its own **Pan** control inside the send
  popup.

The value under each knob shows the setting, or "off". Bipolar knobs (`GAIN`
and `PAN`) light neutrally from center; `HPF` and `LPF` rings are green while
active and grey while off. The filters sit before the EQ and switch on and
off without clicks; the EQ panel has the same controls.

**Ø** inverts the polarity, **MONO** sums the strip to mono.

!!! note "Coming from VoiceMeeter Virtual Inputs?"
    Instead of separate driver-backed "Virtual Inputs" (`Voicemeeter Input`,
    `Voicemeeter AUX Input`), any OpenMix strip can pull **Application
    audio** or **Windows output (loopback)** directly in
    user mode. Windows 10 2004 and later support per-process and device
    loopback natively, so no virtual driver is needed for inputs. See
    [Windows and audio setup](getting-started.md#windows-and-audio-setup)
    for which Windows default output device to pick.

### Mix Windows apps

Click the source at the top of a regular input strip. Choose **Mix Windows
apps** and click **Add app** for each program. If the strip already captures
an app, it stays in the mix. Adding the first app replaces any other kind
of input. Each executable appears once, including its child processes.

- Drag a slider to change one app's volume. Double-click for 0 dB.
  **Mute** silences that app in the mix. **Remove** drops it from the strip.
- The apps share the strip's processing, fader and sends. Use separate
  strips if you need different effects or destinations.
- Sessions save the list, levels and mutes. Scenes adjust levels and mutes
  for matching apps. If one app closes, the others keep playing. OpenMix
  reconnects the missing app automatically.

### Restore app isolation

If an app starts playing on a different Windows output, OpenMix checks
again before offering **Restore**. The button requests the saved output
for that app only. The other apps on the strip keep playing. If you
missed the notification, open **Mix Windows apps > Isolate** and choose
**Restore** for the affected app. **Isolate** is at the bottom right,
below **Remove**.

The check needs a saved isolation device and sound from the app. OpenMix
leaves split playback alone when a session is still active on the assigned
device. If the app keeps overriding Windows, check its own speaker and
voice chat settings. A locked source must be unlocked before restoring it.

If you hear an app twice or still hear it after muting, Windows may also
be playing it directly. Click **Isolate** and choose an unused output for
the whole group. OpenMix picks a free virtual cable when one is available.
The [APP 2X warning](setups.md#hear-apps-only-through-openmix) identifies
an app and a bus playing to the same Windows output. Hover over the input
to see the device. The check leaves your routing unchanged.

Each app uses its own Windows capture buffer. OpenMix combines the streams
in the current audio block, so grouping adds no extra block of delay.
Windows capture, device buffers and effects can still add latency. Check
**Audio Health** for each app's buffer and dropouts. To reconnect just
one source, open **Restart capture** and choose the app on that strip.
[Signal paths](troubleshooting.md#find-the-cause-of-a-silent-strip)
shows the connection state, mute settings and sends.

## 2. Processing

### Reset a processor

Right-click an effect key and choose **Reset** followed by the effect name.
For example, **Reset EQ** restores that equalizer and its on/off state.
The high-pass and low-pass controls above the strip keep their values.
Right-click **Voice pad** to reset the pad independently.

Right-click the **Processing** header to reset the built-in effects on
just that strip, or the EQ and compressor on just that bus. This includes
hidden effects in the section. Faders, sends, the ducking source and insert
plugins stay in place. Click **Undo** on the notification to restore the
previous settings.

Eight keys in two columns (`NR`, `Gate`, `EQ`, `Comp`, `DS`, `Duck`, `Rev`,
`Lim`), amber while on. Click a key for its **Pro-Suite** panel (with presets,
A/B compare, Undo/Redo and clickable/wheelable/type-editable parameter pills),
or use the **`Simple`** toggle in the panel header to switch live to the classic
compact rotary-knob view. Space switches a key on or off without opening it.

![The Compressor panel on a mic: the transfer curve with draggable threshold and ratio points, a live level and gain reduction history, and parameter pills for threshold, ratio, knee, attack, release, makeup, sidechain filter, lookahead and mix.](../assets/editor-compressor.png){ .desk-shot width="700" height="434" loading=lazy }

- **NR** noise removal offers two choices. **RNNoise** is lightweight and
  adds about 20 ms at 48 kHz; other sample rates add about 1 ms for
  resampling. **DeepFilterNet 3** is higher quality, uses more CPU and runs
  on a background thread started on demand. With the low-latency model it
  adds a fixed 33 ms at 48 kHz with 128-sample buffers (about 23 ms constant
  worker buffering plus 10 ms model delay), or up to 40 ms on larger audio
  buffers, with smooth dry/wet transitions so audio never stutters or shifts
  delay mid-speech. The standard model adds 20 ms more. Linked strips are
  delayed to match. The model is not bundled: pick **DeepFilterNet 3**, then use
  **Download** in the NR panel for the verified official low-latency model, or
  **Install...** to import a local `DeepFilterNet3_ll_onnx.tar.gz` (low latency) or
  `DeepFilterNet3_onnx.tar.gz` archive. OpenMix stores it in
  `%APPDATA%\OpenMix\Models` and uses the low-latency one when both are there.
- **Gate** turns the strip down while it's quiet, with Attack (`0.1–100 ms`),
  Hold (`0–500 ms`), Release (`10–1000 ms`), **Hysteresis** (`0–18 dB`),
  sidechain **HPF** (`20–500 Hz`), and lookahead (`0–10 ms`).
- **Comp** evens out loud and quiet parts across six selectable styles
  (**Clean**, **Classic**, **Vocal**, **Opto**, **Punch**, and Pro-C 3 style
  **TTM / "To The Max"** 3-band upward+downward compression at `90 Hz` and
  `2.5 kHz`), with Threshold, Ratio (`1–20:1`), Knee (`0–18 dB`), Attack, Release,
  Auto or Manual Make-up, sidechain **HPF** (`20–300 Hz`), Lookahead (`0–10 ms`),
  and **0–200% Mix** (extreme parallel delta above 100%).
- **DS** softens harsh S sounds (detector `2.5–12 kHz`), with **Split**
  high-shelf or **Wideband** attenuation plus a transient **Listen** button to
  audition isolated sibilance.
- **Duck** lowers this strip while another strip has signal (music under your
  voice), with Attack (`0.1–100 ms`), **Hold** (`0–500 ms`), and Release
  (`10–1000 ms`).
- **Rev** adds a stereo Freeverb-derived room reverb after inserts and the
  voice pad (so pitch correction and dynamics track your dry voice cleanly),
  with **Room**, **Damping**, **Pre-delay** (`0–100 ms`), **Width**, **Mix**,
  post-tail **Brightness** (`-1..+1`), and adjustable wet **HPF** (`20–500 Hz`).
- **Lim** is a per-strip 4x-oversampled lookahead true-peak limiter (`48`
  samples / `1 ms` @ `48 kHz` latency, compensated across strips) with
  **Transparent**, **Punchy**, **Modern**, and **Dynamic** styles, **Drive**
  (`0–24 dB`), **Ceiling** (`-24..-0.1 dBTP`), **Release** (`10–500 ms`), and a
  1:1 gain-matched **Audition** switch.

![The Noise removal panel: model choice (RNNoise or DeepFilterNet 3), suppression amount, the neural voice activity graph, and Clean-up switches for breaths, plosives and clicks.](../assets/editor-noise-removal.png){ .desk-shot width="580" height="588" loading=lazy }

### The EQ

**Pro-Q 4 mode (default)** provides up to **16 bands** on every strip and bus
with nine shapes (`Bell`, `Low Shelf`, `High Shelf`, `Low Cut`, `High Cut`,
`Notch`, `Band Pass`, `Tilt Shelf`, `Flat Tilt`), cascaded slopes up to
`96 dB/oct` Brickwall, per-band stereo placement (`Stereo`, `Left`, `Right`,
`Mid`, `Side`), per-band **Dynamic EQ** (Auto or Manual threshold), `Clean /
Subtle / Warm` Character modes, **Auto Gain**, Output trim, Band **Solo**, A/B
compare, and local Undo/Redo. Click **`Simple`** in the header to switch back
to the classic 8-band knob view at any time.

![The EQ panel on a mic: a high-pass filter at 90 Hz over the live spectrum of the voice, with buttons to add bands, the HPF and LPF, presets, A/B compare and the analyser.](../assets/editor-eq.png){ .desk-shot width="840" height="528" loading=lazy }

- Double-click the plot to add a band; drag a point to adjust frequency and gain
  (`+/-30 dB`), scroll over a band for Q (`0.025–40`), `Ctrl+drag` vertically
  for Dynamic Range, or `Alt+drag` to solo a band.
- Unused bands cost zero CPU. While open, a live 2048-point pre/post-EQ **RTA
  spectrum** overlay renders behind the curve at zero cost when closed.
- Stereo biquads run vectorized with SSE2 SIMD, and silent strips enter a
  quiescent fast-path while keeping their reported plugin/NR latency constant.
- On strips the panel also manages the pre-EQ HPF and LPF.
- Legacy 8-band and 3-band sessions load into slots 1–8 cleanly with full
  backward compatibility.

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

Right-click or double-click either readout to type a value. The editor uses
the units shown on the pad. In *Voice*, 75% brightness puts the dot three
quarters of the way from the bottom to the centre line. Above that line,
the same field controls echo from 0 to 100%. For tone tilt, `Lo 35%` and
`-35` give the same setting.

- *Voice*: X = 3-band constant-Q EQ tone tilt from Lo (full) to Hi (bright).
  Y = the lower half boosts high-end brightness/presence (`10 kHz`), and the
  upper half adds a mono-summed low-passed slapback echo (`20–40 ms`).
- *Pan*: X = constant-power pan, Y = stereo width (100 to 200%).
- *Color* blends Warm, Bright, Radio and Close Mic. The readouts measure
  position from left to right and bottom to top. Both read 50% at the centre.
- *Space*: X = pan, Y = distance (quieter, darker, with early reflections).
- *3D 7.1 (Binaural)*: places the source anywhere on a virtual 5.1/7.1 surround
  stage (`Front L/C/R` at the bottom, `Side L/R` in the middle, `Rear L/180°/R`
  at the top). Azimuth is measured in degrees from the front. Distance runs
  from 0% at the centre to 100% at the edge in that direction.
  The headphone effect uses Woodworth spherical-head ITD,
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
- **LATENCY** shows this strip's own processing delay (noise removal,
  lookahead processors and plugins). Strips paired in the same **Link group**
  (`1–4`) on a shared active bus are automatically delayed to match the slowest
  linked strip so multi-mic or stereo pairs stay phase-aligned, while unlinked
  game/music strips are never delayed by another strip's denoiser. Click
  the readout for a breakdown of where the delay comes from.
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

## Acoustic echo cancellation

If people on a call hear themselves through your speakers, open the mic strip's
three-dot menu and choose **Acoustic echo cancellation**. Select the hardware
bus that plays the call through your speakers. Use a mono mic input or switch
on **MONO**. Send the mic to your call mix and keep it out of the speaker
bus. **Never send to** can enforce this across scene changes.

Play some audio through that bus. Reopen the menu to check the estimated delay
or see why cancellation paused. Try 50% or 75% strength if the voice sounds
less natural at 100%. Choose **Off** when using headphones.

The filter listens to the selected bus before private previews and local-only
music are added. It cannot cancel playback from other applications that bypass
that mix. The direct monitoring tap remains unprocessed.

## Direct monitoring

**Direct monitoring** in the three-dot menu lets the monitor bus hear the
mic straight after its input gain, before noise removal, processing and
plugins, so you hear yourself with no added delay. Every other bus (your
stream, call or recording) still gets the processed sound. Mute and the
fader still apply to it.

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
