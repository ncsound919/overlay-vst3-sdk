# MPC3000 UI

React 19 + Vite + Tailwind v4 front end for the MPC3000 plugin. Runs standalone
in a browser against a mock backend, and inside the JUCE plugin unchanged.

```
npm install
npm run dev      # http://localhost:3000  — mock backend, no plugin needed
npm run build    # → dist/  — embedded by plugin/CMakeLists.txt
npm run lint     # tsc --noEmit
```

## What works right now (mock backend)

- Editor workspace: waveform with min/max + RMS, slice band tinted by detector
  confidence, draggable boundaries, double-click split/remove, wheel zoom,
  shift-wheel pan, rAF playhead.
- Slice strip: proportional blocks, selection, duration readout.
- Pads: 4×4 grid, A–D banks, velocity by hit position, QWERTY (`1-4 / Q-R / A-F / Z-V`).
- Pad inspector: 7 voice parameters per pad, wired to the parameter catalogue.
- Machine: 240×64 LCD, soft keys, data-wheel buttons.
- FX: five slots with bypass; knobs bound to the catalogue.
- Transport: play/stop/record/rewind, bar.beat.tick, tempo, swing (mock clock).

## Architecture

```
src/
  types/protocol.ts      THE contract: messages, events, parameter catalogue
  bridge/JuceBridge.ts   WebView2 native-function transport + mock fallback
  bridge/MockBackend.ts  faithful in-browser processor (all messages implemented)
  state/store.ts         tiny store + useSyncExternalStore selector hook
  hooks/useEngine.ts     boot (UI_READY) + every action, as plain functions
  lib/peaks.ts           binary peak pyramid parsing + synthetic peaks for mock
  lib/keymap.ts          QWERTY→pad, global shortcuts
  components/            layout, controls, editor, pads, machine
  workspaces/            editor, pads, machine, fx
```

Two rules that keep this fast:

1. **Selectors must return primitives or existing references.** `useEngineState`
   compares by identity. Never return a freshly built array.
2. **60 Hz values never enter React state.** The playhead is a ref read by a
   `requestAnimationFrame` loop on a separate overlay canvas, so the waveform
   layer repaints only when zoom, scroll, slices or selection change.

## Contract notes

- Every message carries `{ protocolVersion, seq, type }`. A version mismatch
  should surface as an `ERROR`, never as silent misbehaviour.
- Parameters travel **normalised 0–1**; C++ denormalises through the spec.
- Knob drags send `GESTURE_BEGIN` / `GESTURE_END` so host automation records one
  gesture instead of a write per pointer move.
- Waveform peaks and LCD frames are **never** JSON. They are fetched from the
  resource provider:
  - `/peaks/<sampleId>/<level>.bin` (magic `MPKP`, Int16 min/max/rms)
  - `/machine/frame/<seq>.png`
- Audio is never played in the webview. Every audition goes through the plugin's
  output so it stays locked to the host clock.

## Deliberately stubbed

| Item | State | Note |
|---|---|---|
| `SAMPLE_IMPORT` | mock returns a synthetic 4 s loop | real C++ opens a native `FileChooser` |
| Drag-and-drop import | not wired | WebView2 gives no file path; needs the size-capped chunk path |
| `FX_CHAIN_SET` | local bypass state only | wire to `engineActions` once C++ owns the chain |
| Spectral underside | not built | planned in `UI_SPEC.md`, needs STFT data from C++ |
| Slice commit re-index | mock reassigns pads | real C++ must preserve slot ids |
| `MachineInput` codes | placeholders (0…6) | map to the real panel bridge key table |

## Next session

1. `npm install && npm run dev`.
2. Drag the waveform, chop, hit pads — confirm the interaction feels right.
3. Replace the placeholder visuals with the real design pass (tokens live in
   `src/index.css`).
4. When the C++ side lands, `npm run build` and re-run CMake; the WebView serves
   `dist/` through `provideResource()` and nothing in `src/` changes.
