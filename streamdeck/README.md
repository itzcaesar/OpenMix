# OpenMix for Stream Deck

The Stream Deck plugin in `io.github.itzcaesar.openmix.sdPlugin/`. User guide: the Stream Deck
section of [the remote guide](../website/docs/docs/remote.md).

It is plain Node.js with no npm packages: Stream Deck runs it on Node 20, and `bin/ws.js` is a
small WebSocket client for both Stream Deck and OpenMix's remote (`ws://<host>:<port>/ws`).

| File | What it does |
|---|---|
| `bin/plugin.js` | Joins Stream Deck and OpenMix, sends a command per key press or dial turn, lights keys from OpenMix's state |
| `bin/actions.js` | What each action sends and what its key shows (no I/O) |
| `bin/ws.js` | The WebSocket client and frame parser |
| `ui/inspector.html` | The settings panel Stream Deck shows for a key |

## Test

```
node --test streamdeck/test/plugin.test.js
```

The end-to-end test needs `build/OpenMixAppTests_artefacts/Release/OpenMixAppTests.exe` (built by
CMake) and runs the plugin between a fake Stream Deck and a real OpenMix remote server; without the
exe it is skipped.

## Try it in Stream Deck

Copy the `.sdPlugin` folder into `%APPDATA%\Elgato\StreamDeck\Plugins\` and restart Stream Deck.
CI packs the same folder as `OpenMix.streamDeckPlugin` for each release.
