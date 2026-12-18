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

**Exclusive mode** lets OpenMix use a Windows output directly and can reduce
the delay between headphones and a second device. Other apps lose direct
playback to that output while OpenMix holds it. Check the output menu to
switch back to shared audio. If Windows refuses exclusive access, check the
message for the actual device state. The device may be shared or disconnected.

When the main device uses ASIO or exclusive WASAPI, OpenMix can offer to try
exclusive mode on an additional physical output. **Not now** dismisses the
offer for this run. **Don't ask again** remembers that choice for this device.
The manual option remains available on supported outputs.

**Latency** includes the delay from active bus inserts, compressor lookahead
and true-peak processing. This is an estimate. To measure the delay through
the whole system, record a physical loopback at the same rate and buffer size.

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

### Choose which bus controls to show

Right-click **EQ**, **Comp** or **Voice pad** and choose **Hide on this bus**
or **Hide on every bus**. Left-click still opens settings. Use **Undo** to
restore the buttons you just hid.

Use **View > Built-in controls > All buses** for every output. To adjust
one bus, open **Show on this bus > Built-in controls** in its three-dot
menu. You can hide EQ, compression, the limiter, loudness and the Voice pad
button independently. The remaining keys fill the row, including on the
folded desk. Hiding the limiter or loudness controls leaves their audio
settings intact.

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

### Routing presets

Open **Mixer > Routing matrix > Presets**. Match **Listen**, **Call** and
**Capture** to your buses. Use **Skip** to leave a bus alone. If you need
another output, close the preview and use **+ Bus** on the desk.

![Gaming preview with three proposed send changes and a protected Music send to B1.](../assets/routing-presets.png){ .desk-shot width="660" height="402" loading=lazy }

| Preset | Listen | Call | Capture |
|---|---|---|---|
| Gaming | Apps, callers and private audio | Mic | Game or app |
| Streaming | Apps, callers and private audio | Mic | Mic, apps and callers |
| Podcast | Apps, callers and private audio | Mic | Mic and callers |
| Voice Call | Apps, callers and private audio | Mic | Off for assigned strips |

Check each strip's suggested role. **Private** goes only to Listen among
the selected buses. **Keep sends** leaves that row alone. Review the
highlighted changes, then click **Apply sends** or **Cancel**. Use
**Ctrl+Z** to undo the mix change.

Presets keep your devices, send levels, processing, locks and protected
routes. They leave other buses, the soundboard and media player alone.
If a selected bus feeds another bus or receives a feed, review the feed
in the matrix or skip that bus before applying. Use [Trace routes](#trace-a-route)
to check the final paths.

### Trace a route

In **Mixer > Routing matrix**, click **Trace routes**. Pick a strip in the
top-left list. Follow each line to a bus and then to its assigned device.
The diagram shows the current settings. Use **Audio health > Signal paths**
to check whether the source is connected.

For example, to check that your browser reaches your headphones only,
select its strip. Look for **A1** and the name of your headphone output.
If **B1** feeds your microphone cable, check that its send is off or protected.
Click **A1** to check if it also feeds **B1**. The IDs remain visible even
when you rename a bus.

![Music feeds A1, B1 is protected and B2 is held because it feeds B1.](../assets/diagram.png){ .desk-shot width="660" height="402" loading=lazy }

In this example the main device is offline. The send to A1 is still enabled,
but you need to choose an output device before you can hear it.

- **Protected** blocks a direct send. **Held** means another bus in the path
  would reach a protected destination.
- **Paused by solo** means solo has temporarily stopped a feed to the monitor.
  **ALT** identifies an alternate output pair.
- Selecting a bus follows its own output and downstream feeds. Click
  **Edit matrix** when you want to change a send.

## Routing protection

To keep callers from hearing themselves, open the Discord strip's three-dot menu,
choose **Never send to** and tick the bus you send back to Discord. You can also
right-click a strip send in **Mixer > Routing matrix**, or focus it and press **M**.

- **LOCK** clears the direct send. Untick the rule to unlock it, then switch the
  send on separately if you want it back.
- **HELD** marks a send that would reach the protected bus through one or more
  bus feeds. If A1 feeds B1 and the strip is protected from B1, the strip also
  stays out of A1. Other strips can still use both buses. Remove the feed and
  any enabled A1 send on that strip resumes. Hover the key to see which bus
  caused the hold.
- The sidebar grid shows **L** and **H**. The phone disables both kinds of sends.

The rule belongs to the strip and bus slots in this session. It survives
reordering, source changes, scene recall, mix-minus, presets and undo.
It also applies to pre-fader sends, direct monitoring, solo and talkback.
Removing the strip or bus clears the corresponding rule.

Protection controls new audio entering those routes. It cannot recall sound
already buffered in a device or effect. The strip's own recording and the
separate **Mix** recording still include the strip. If you capture the same
app on another strip, set a rule there too.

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
