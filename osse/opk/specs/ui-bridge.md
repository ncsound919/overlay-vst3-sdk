# UI bridge spec (v0.1)

Scope: React UI running in an embedded WebView, talking to `opk_core` through
a JSON bridge. The audio thread never touches the WebView.

## Transports

| Platform | WebView | UI -> native | native -> UI |
|---|---|---|---|
| Windows | WebView2 | `window.chrome.webview.postMessage` | `postMessage` + `addEventListener` |
| macOS | WKWebView | `webkit.messageHandlers.opk.postMessage` | `evaluateJavaScript` |
| Linux | WebKitGTK | `window.webkit.messageHandlers.opk` | `run_javascript` |

The bridge client hides the difference behind one interface and a mock
transport for browser development.

## Messages

Every message is a JSON object with `type` and a monotonically increasing
`seq` where ordering matters.

| Direction | Type | Payload |
|---|---|---|
| UI -> plugin | `param.begin` | `{ id, seq }` |
| UI -> plugin | `param.set` | `{ id, value, seq }` (normalised 0..1) |
| UI -> plugin | `param.end` | `{ id, seq }` |
| UI -> plugin | `action` | `{ id, payload?, file?, seq }` - button/file/curve widget; `file` asks for a native chooser |
| UI -> plugin | `preset.load` / `preset.save` | `{ path? , data? }` |
| UI -> plugin | `ui.resize` | `{ width, height }` |
| UI -> plugin | `ui.ready` | `{}` |
| Plugin -> UI | `init` | `{ params: [...], stateVersion, uiState, plugin? }` |
| Plugin -> UI | `param.changed` | `{ id, value, text }` |
| Plugin -> UI | `plugin.state` | `{ data }` - plugin-specific JSON (IR info, ...) |
| Plugin -> UI | `meters` | `{ values: { [id]: number } }` throttled 30-60 Hz |
| Plugin -> UI | `preset.changed` | `{ name, data }` |
| Plugin -> UI | `bridge.error` | `{ message }` |

## Parameter gestures

- `param.begin` tells the host to start an automation gesture.
- `param.set` carries normalized values during the gesture.
- `param.end` closes it.
- The VST3 adapter forwards begin/end to `IEditController::beginEdit` /
  `endEdit`, so DAW automation records one gesture, not a thousand points.
- Edits always travel UI -> controller -> host. The UI never writes the
  audio-side value directly.

## State

`init` is sent once after the UI reports `ui.ready`:

```json
{
  "type": "init",
  "params": [
    { "id": "cutoff", "name": "Cutoff", "unit": "Hz", "min": 20, "max": 20000,
      "default": 1800, "value": 1800, "text": "1.80 kHz", "kind": "continuous" }
  ],
  "stateVersion": 1
}
```

## Meters

Audio thread -> lock-free ring buffer -> UI timer (30-60 Hz) -> WebView.
Meters are best-effort and coalesced: a dropped frame is fine, a blocked
audio thread is not.

## Assets and security

- The React build is embedded in the binary and served from memory through a
  virtual origin (WebView2 virtual host mapping, WKURLSchemeHandler,
  `webkit_web_resource` on Linux). No local file paths, no network.
- CSP: `default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'none'`.
- Dev mode may load the Vite server behind an explicit `OPK_UI_DEV_URL`
  build flag that is off in release.
- No `eval`, no remote content, no Node integration.

## Mock mode

`@opk/ui` ships a mock bridge that implements the plugin side in TypeScript
with the same message types, so React work needs no DAW and no native build.

## Implemented (v0.1)

- Windows only: WebView2 in a child HWND of the host's `IPlugView` parent.
- Transport: native -> UI via `ICoreWebView2::PostWebMessageAsJson`; UI ->
  native via `postMessage(JSON.stringify(...))`, read with
  `TryGetWebMessageAsString`.
- Messages implemented: `ui.ready`, `param.begin`, `param.set`, `param.end`,
  `action`, `init`, `plugin.state`.
- Actions: a surface `file` widget sends `action` with `file: true`; the
  adapter shows a native file chooser and forwards the path to
  `opk::Plugin::uiAction()`. When the action payload is `folder`, the adapter
  shows a native folder chooser instead (used e.g. by DrumO's user sample
  folder). A `curve` widget sends `action` with a `payload`
  string. The plugin's refreshed `uiStateJson()` is posted back as
  `plugin.state`. The init message carries the same payload as `plugin`.
  Non-file actions are forwarded directly.
- Assets: the single-file React build is embedded as chunked raw string
  literals and served with `NavigateToString`; the CSP blocks every network
  origin. Nothing is read from disk at runtime.
- One WebView2 environment per process
  (`%LOCALAPPDATA%\Overlay\OPK\WebView2`), one controller per view, COM STA
  initialised once.
- The view holds a reference across asynchronous creation, so the host may
  release it immediately after `removed()`.
- Verified: GUI-enabled pluginval strictness 5 and 10 PASS, VST3 SDK
  validator 47/47.
- Meters: the audio thread publishes block peaks into `opk::MeterRegistry`
  atomics (`setValue`, wait-free); a 33 ms WebView timer posts
  `{type:'meters', values:{id: dB}}`; `@opk/ui` keeps a per-meter
  subscription store (`useMeter` + `useSyncExternalStore`) so a 30 Hz update
  re-renders only the meters, never the knob rack.
- Design SDK: semantic tokens (surfaces, lines, text, accent, semantics,
  type, space, radii, motion) with three themes - `rack` (VE-1), `tape`
  (Custom Studio Tape) and `pitch` (Pitch-O) - plus SVG knob, toggle, panel
  and meter components.

Not yet: `param.changed` pushed from host automation, meters, preset
messages, UI-initiated resize, macOS/Linux transports, and a live bridge E2E
test (only the mock bridge path is exercised so far).
