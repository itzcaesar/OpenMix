# Buses & outputs

The bus row is OpenMix's **Master section** on the right side of the
desk, separated from the input strips by a divider. Up to 8 buses, added
and removed at runtime with **+ Bus**. The bus row is split into
**Hardware** (A1–A4) and **Virtual** (B1–B4) groups with a divider
between them. **+ Bus** asks for the group first, then an optional
custom name, and takes the next free slot in that group. Once B1–B4 are
in use, a new virtual bus takes a free hardware slot (B5, B6 and so on),
so with only two hardware buses you can have six virtual ones. Hardware
buses never take virtual slots.

## Output

An output pair of the main device, any Windows output device,
**OpenMix Virtual Bridge (`OpenMixASIO`)** on `B1–B4` (shared-memory audio for
user-mode DAWs and Phase 7 driver testing), or **Not connected** (internal
only, which still feeds recording and the replay buffer). Each bus can use a
different device: A1 headphones, A2 speakers, B1 a virtual cable for Discord or
OBS. Extra devices run on their own clocks; OpenMix resamples them and corrects
the drift, which adds a few ms on those devices only (about 4–5 ms in the default
low-latency mode, 10–25 ms with it off). How many cables you need and complete
setups for calls and streaming: [Setups & best practices](setups.md).

**Exclusive mode** (in the output menu once a bus is on a Windows device) opens
that device the way VoiceMeeter's WDM driver does: OpenMix gets it to itself,
past Windows' mixer and the device's sound effects, at its smallest buffer.
Use it when a second device plays alongside a low-latency main device, for
example laptop speakers on A2 for extra low end next to headphones on an ASIO
interface on A1: in shared mode the speakers can lag the headphones by 40 ms or
more. Other apps can't play to that device while OpenMix holds it, and the
button shows **EXCLUSIVE** while it's on. If Windows refuses (another app holds
it exclusively, or it doesn't support the main sample rate), the bus stays in
shared mode and tries again when it reconnects. It isn't offered for virtual
cables, which drop most of an exclusive stream. When the main device is ASIO
(or exclusive WASAPI), OpenMix asks once per device whether to turn it on;
**Not now** isn't asked again, and the output menu still has the option.

!!! note "Adding buses vs. drivers"
    Output buses are software mixing buses inside OpenMix: adding or
    activating a bus does **not** require a separate audio driver per bus.
    **Hardware (`A`)** buses route to physical outputs or extra channels on
    your main interface. **Virtual (`B`)** buses only need a virtual
    audio endpoint when another app (Discord, OBS, Zoom) needs to pick
    that bus as a microphone: today you point a `B` bus at a third-party
    virtual cable (`CABLE Input`), and in [Phase 7](roadmap.md) **one**
    OpenMix virtual driver will expose multiple virtual endpoints at
    once.

## Custom names

Rename a bus from its three-dot menu (empty = the default A1..A4 /
B1..B4). The name is shown on the bus's name plate, on the strips' send keys, in
the soundboard and in recording. A bus never changes group when renamed:
slots A1–A4 are always **Hardware**, B1–B4 always **Virtual**.

## Limiter, loudness and meters

- **LIMITER:** the gain reduction of the safety limiter (`-0.3 dBFS` ceiling), as
  a number and a bar, plus a clickable badge showing **`SAFE`** or **`-1 dBTP`**
  to toggle the bus true-peak limiter directly from the column. It reads
  "LIMIT" in red while the limiter is working hard.
- **MON** is lit on the **monitor bus**, the bus where soloed strips are
  heard. Click MON on another bus to move it there, or on the lit one to
  have no monitor bus. Right-click it for the monitor controls: **Dim**
  (-20 dB by default, set under Dim level), **Mono check** (hear how the
  mix folds down to mono) and **Alt speakers** (the monitor bus plays on
  another output pair of the main device, set under Alt speakers output).
  The key reads DIM or MONO while those are on.
- **True-peak limiter** (bus menu): holds the bus at -1 dBTP, the level
  streaming platforms ask for. It looks for peaks between samples (4x
  oversampling), so the audio stays under -1 dB after it's encoded or
  played. It adds about 0.15 ms of delay and fades in and out without a
  click. The safety limiter still runs after it.
- **Loudness** is the short-term LUFS (the number streaming platforms
  normalise to), with the normalisation target and gain when normalisation
  is on. The bus strip shows the live spectrum only; the full analyser
  has the momentary and integrated numbers.
- **Meters** show peak (the LED ladder) and RMS (the solid bar inside
  it): peak catches transients, RMS shows how loud the bus actually
  sounds. The same RMS bar is on every strip and on the soundboard.
- **Loudness normalisation** (the box under the LUFS readout, or the
  bus's three-dot menu): a slow gain that
  pulls the bus towards -14 LUFS (streaming), -16 or -23 (broadcast),
  clamped to +/-12 dB and smoothed so it never pumps on a drum hit. It
  measures the bus the way the LUFS readout does (K-weighted, about a 3 s
  window), so the target and the readout agree, and it sits before the bus
  fader, so the fader still trims the result. It holds its gain in silence
  instead of turning the noise floor up, and glides back to unity when you
  switch it off. It is saved with the session and with scenes.

## Processing and inserts

**EQ**, **Comp** (including the Pro-Q 4 16-band EQ, 6-style Compressor with **TTM**
and `0–200%` Mix, plus the header **`Simple`** toggle) and **Voice pad** keys
and up to 6 **inserts** (built-in **Pitch Correction**, **Voice Changer** and
VST3 plugins, all 6 slots visible without scrolling), the same as on a strip.
Click **PROCESSING**, **INSERT**, **ANALYSER**, **LIMITER** or **LOUDNESS** to
collapse or expand any section on a bus (**Alt+click** toggles all columns;
collapsed headers display an amber dot when active).
Switching EQ or Comp fades over about 20 ms, so it never clicks.

**Bus path:** sum, EQ, compressor, inserts, voice pad, loudness normalisation,
fader, monitor dim and mono (monitor bus only), true-peak limiter, safety
limiter.

## Analyser

A live spectrum on the bus column. Click it for the full **analyser**:
spectrum plus momentary, short-term and integrated loudness, the highest
true peak (dBTP) and phase correlation (+1 is mono, 0 is wide stereo,
below 0 cancels when summed to mono). **Reset integrated** also resets the
true peak.

## Routing matrix

**Mixer > Routing matrix** shows every strip and bus down the side and
every bus across the top. A cell's key turns the send on and its knob sets
the level.

- **Strip rows** are the strips' own sends (the same keys and knobs as on
  the strip).
- **Bus rows** feed one bus into another, after its fader and limiter. For
  example, feed B1 (the stream mix) into A1 to hear what the stream hears.
- A feed that would make a loop (B1 into A1 while A1 already feeds B1) is
  greyed out.
- While something is soloed, feeds into the monitor bus pause, so solo
  still plays only the soloed strips.

Feeds are saved with the session and in scenes.

## Bus menu

The three-dot menu is grouped by section headers: rename the bus, colour and
icon, **Show on this bus**, analyser, loudness normalisation, monitor bus
(where solo plays) and its monitor controls, true-peak limiter, **Link group**
(`Bus Group 1–4`, faders and mutes move together and connect to the **Bus
Groups** view inside **Mixer > Fader groups**), talkback to this bus, collapsible
sections, and remove the bus.

## Output and routing best practices

- **Separate buses by destination:** Keep `A1` as your **Monitor (`MON`)**
  bus for headphones (so Solo, Dim, Mono check and Alt speakers only affect
  what you hear), `B1` for your stream/OBS mix, and `B2` for Discord/guests.
- **Prevent echo on calls:** Use **Mix-minus** (from the caller strip's menu)
  on `B2` so guests hear everyone except themselves.
- **Stream headroom:** Enable the **True-peak limiter** (`-1 dBTP`) on stream
  and recording buses so AAC/Opus/MP3 encoding doesn't clip inter-sample
  peaks, and mix so the safety limiter (`LIMITING`) only catches occasional
  peaks rather than running continuously. Use the **Analyser** to check
  integrated LUFS and keep phase correlation above `0`.
- **Multitrack safety net:** When recording live via
  [Recording and replay](creator.md#recording-and-replay), set Record options
  to save **both strips and buses** in **24-bit** or **32-bit float** WAV so you
  always have isolated stems alongside your bus mixes.
