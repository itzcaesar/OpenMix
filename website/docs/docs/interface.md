# Interface & themes

OpenMix is laid out like a hardware mixing desk: narrow columns side by
side, every one built from the same sections in the same order. People
keep it open for hours next to a game, a DAW or OBS, so it has to read at a
glance and then stay out of the way.

The full design direction lives in the repo at `docs/DESIGN.md`.

## Follow a signal on the desk

Hover over a strip to highlight the buses it feeds. Hover over a bus to
see the strips and other buses feeding it, along with its own downstream
feeds. A solid green outline follows the outside of the channel under
the pointer. Dashed outlines mark its connections. The highlights follow
enabled sends, including quiet sources.
A protected send or a monitor feed paused by solo stays dark. To check
mute, input activity or the output device, right-click the name and select
[Why is this silent?](troubleshooting.md#find-the-cause-of-a-silent-strip).

## Fold one strip or bus

Open the channel's three-dot menu or right-click its name. Choose **Fold
this strip** or **Fold this bus**. The fader and meter stay available.
Use the same menu to unfold it. This saves space without changing any
sends or processing.

**Ctrl+Shift+F** folds the whole desk. Press it again to return to your
individual choices. If the whole desk is folded, unfold it first to
change just one column. OpenMix saves those choices with the session.

![The Music strip and B1 bus folded beside full-width channels. A solid green outline around Mic and a dashed one around A1 show the route.](../assets/mixed-fold.png){ .desk-shot width="720" height="916" loading=lazy }

## The window

When you minimize OpenMix or hide it in the tray, the desk pauses meter
and control updates. Audio, recording, automatic recovery, remote commands
and scene automation continue. The desk refreshes when you bring it back.

OpenMix remembers the main window position, size, maximised state and scroll
positions on the mixer and sidebar. Leave **Audio health** open when you quit
to restore its position, view and scroll offset. If you start in the tray, it waits
until you show the mixer.

- **Header:** OpenMix, the **Mixer**, **View** and **Setup** menus, the
  scene stepper (**<**, the scene picker, **>**, **Store**, **New**),
  **Record** with its options, **Replay**, **Soundboard**, and the window
  buttons. The header is also the title bar: drag it to move the window,
  double-click it to maximise or restore.
- **Desk:** input strips on the left, then the buses, grouped
  **HARDWARE** (A1 to A4) and **VIRTUAL** (B1 to B4, up to 8 buses total) with
  a divider between the groups.
- **Sidebar & Soundboard / Media Player:** a resizable tabbed right sidebar
  (header **Sidebar** button / `Ctrl+B`) switching between **Soundboard**
  (and embedded **Soundboard Browser** / utilities) and **Media Player**
  (video/visualizer stage, transport, playlists/queue, and pop-out **Cinema**
  & **Media Editor** windows using OpenMix's custom `26 px` title bar). When on
  the Soundboard tab with media loaded or playing, a persistent mini now-playing
  bar sits along the bottom of the sidebar.
- **Bottom bar:** `LIVE` / `OFFLINE` status pill, engine CPU%, recording,
  plugin scan and `LOCKED` badges, a clickable `Web` chip when Phone Remote
  is enabled, and on the right the audio device capsule (driver, sample rate,
  buffer/latency and dropouts). When audio is offline, **Choose audio device**
  is highlighted. Click it or the device name to open Audio settings. The
  **Web** chip opens the LAN QR code.

## Menus

- **Mixer:** add a strip, add a bus, show/hide the pinned **Virtual Cable**
  strip, solo before the fader (PFL), the routing matrix, undo and redo,
  save the mix as a new scene, scenes, hotkeys.

**Undo** (Ctrl+Z) and **Redo** (Ctrl+Y or Ctrl+Shift+Z) step through mix
changes: levels, mutes, sends, feeds, processing, the voice pad, plugin
bypass and wet/dry. A whole fader drag is one step, and up to 100 steps are
kept. Pasting a strip is one step too, and undoing it brings back the
strip's plugins and their settings. Adding or removing strips, buses and
plugins, and sources and devices, are not undone.
- **View:** the **Command palette** (Ctrl+K), soundboard, soundboard browser, dark theme, and
  **Console sections** (collapse or expand `Input`, `Processing`, `Inserts` or
  `Sends` across strips, or `Processing`, `Inserts`, `Analyser`, `Limiter` or
  `Loudness` across buses).
- **Setup:** audio device; **Restart audio engine** (Ctrl+R) reopens the
  main device and every extra device; **Auto restart audio engine** does it
  by itself when the main device stops, or whenever any device is plugged
  in or removed. **Load settings** and **Save settings** use a settings file
  (loading restarts OpenMix and keeps your current settings as
  `session-backup.xml`); **Load settings on startup** starts with a chosen
  file every time; **Reset settings** restarts with a fresh desk (also with
  a backup). Then the 6-tab **Settings** window (`General`, `Console & UI`,
  `Audio & Recording`, `Plugins`, `Remote & Integrations`, `Updates & About`),
  hotkeys, recording options, the recordings folder, and checkboxes for close
  to the tray, run on Windows startup, show the window on startup, always on
  top and **Lock controls** (the desk ignores the mouse and keyboard; menus,
  scenes and hotkeys still work).

## Lock individual controls

Right-click a strip or bus name, or open its three-dot menu. Choose
**Control locks** and tick the controls you want to protect. A padlock
replaces the dots while a lock is active. Click it to change the locks.

- Lock **Fader** to keep a level fixed while leaving **Mute** available.
  The fader also stays put when you move a linked or selected channel.
- On a strip, **Sends and routing** protects send switches, levels and
  routing rules. On a bus, **Bus feeds and monitor** protects outgoing
  feeds and monitor selection. To keep a particular source off a bus
  during scene changes, use [routing protection](buses.md#routing-protection).
- **Processing, inserts and voice pad** covers the processor controls,
  plug-in rack and pad. **Source and app assignments** or **Output device**
  protects the device selector. Input strips also offer **Input gain**
  and **Solo and solo-safe**.

These settings stay with the channel in your saved session. They prevent
accidental desk and remote edits. Scene recall, undo, group masters, global
hotkeys and automatic reconnection still work. Choose **Clear individual
locks** to clear the ticks for one channel. **Lock this strip** and the
global **Lock controls** switch are independent.

## Columns

- **The same collapsible grid on every column.** Small-caps section headers
  (`INPUT`, `PROCESSING`, `INSERT`, `SENDS` on a strip; `OUTPUT`, `PROCESSING`,
  `INSERT`, `ANALYSER`, `LIMITER`, `LOUDNESS` on a bus) with a disclosure
  chevron and a 1 px hairline between sections. Click any header to collapse or
  expand that section (`Alt+click` toggles every column at once); an amber dot
  on a collapsed header marks active processing, inserts or sends inside it.
- **Dynamic fader bay with aligned footers.** All 6 insert slots fit visibly
  without scrolling, the fader bay rises per column to fill any collapsed space
  without empty gaps, and the bottom M / S / SAFE (or M / MON) keys, latency
  readout and coloured name plate stay strictly aligned across the desk (`1520
  x 968` default window fits the full desk and Soundboard).
- **Name plates** along the bottom in the channel's colour: grey, teal,
  blue, purple, pink, olive, orange, red or green for strips (from the
  strip menu), fixed colours for buses. The text on each plate is black or
  white, whichever reads better.
- **Monitor bus:** its **MON** key is lit.

## Colour means state

- Panels are neutral grey; colour only says what something is doing.
- **Amber:** a key that is on (processing, sends, MON, the soundboard).
- **Red:** mute, and clipping in the meters.
- **Yellow:** solo.
- **Green:** level: knob rings, meters and the analyser.
- Every state also shows by shape or text (a lit key, "off" under a knob,
  a red edge plus words on a missing device), never by colour alone.

## Command palette

Press **Ctrl+K** (or **View > Command palette**) and type a few letters to find a
scene, media track, soundboard pad, strip or bus control, or an app action.
Arrow keys pick, **Enter** runs it, **Esc** closes.

![The command palette open over the desk, listing scenes to recall, soundboard pads, strip and bus mutes and app actions such as Start Recording, with their shortcuts.](../assets/command-palette.png){ .desk-shot width="1044" height="916" loading=lazy }

## Themes and density

- **Light and dark themes** (**View > Dark theme**, or **Settings > Console & UI**),
  propagating smoothly across the desk, tabbed sidebar, **Cinema** and **Media Editor** windows.
- **Meter peak hold** (**Settings > Console & UI**): *Off*, *Standard (1.5 s)*,
  *Long (4 s)* or *Infinite* (click meter to reset).
- **Embedded typography:** **Inter** for UI labels and **JetBrains Mono** for
  fixed-width numeric readouts (`dB`, `kHz`, `ms`), with a **Smooth AA** vs
  **Grid-fitted** Direct2D rendering toggle and an optional **System** font
  (`Segoe UI` / `Cascadia Mono`) fallback in **Settings > Console & UI**.
  Nothing is drawn smaller than 10 px, so text stays sharp at 100% display
  scaling.

![The same desk in the light theme.](../assets/openmix-desk-light.png){ .desk-shot width="1044" height="916" loading=lazy }

## Accessibility

- Text 4.5:1, large text and component boundaries 3:1, in both themes.
- Every control reachable by Tab, operable by keyboard, with a 2 px focus
  ring in the text colour of the active theme.
- Every control has an accessible title for screen readers.
