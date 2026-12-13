# ui/ — React workspace (AGPL-3.0-or-later)

One React codebase drives every UI surface of Self-Synth:

- **VST3 plugin editor + desktop standalone** — served by **JUCE 8's WebView UI** (`WebBrowserComponent` native integration). The built bundle ships inside the plugin as static assets in `shells/vst/UiAssets/`.
- **Android app** — **React Native** consumes the same components from `packages/design`; the native Kotlin layer stays thin (Oboe audio, JNI to the C++ core, foreground service, lock-screen controls).

## Layout

| Path | Role |
|---|---|
| `apps/plugin-ui/` | The Vite app: log view, chord-grid editor, five feedback buttons + Keep, Next/timer, session/profile panels, dev mode |
| `packages/protocol/` | **The bridge contract.** Versioned, typed message schema between the React UI and the native core (snapshots, Next/Keep/button events, param gets/sets, log edits, provenance requests). This is the ONLY thing shells and UI share — shells contain bindings, never UI logic |
| `packages/design/` | Shared components, theme/skin system (skins are pack-installable), design tokens, and bundled OFL brand faces (`fonts/`). `tokens.css` is the Overlay365-derived Self-Synth token layer; the approved layout prototype lives at `tools/wireframes/session.html` (see `docs/UI-DIRECTION.md`) |

## Rules

- All UI logic is TypeScript here. No music, learning, or storage logic in the UI except by request over the protocol.
- Bridge calls must be total: any snapshot the core rejects is surfaced as an error state, never a silent no-op.
- Protocol changes are versioned and backward-compatible within a release (progression snapshots are immutable and versioned on the native side — PLAN.md §3 threading).
- Screenshot/mockups flow: design tokens live here first, then shell skins reference them via pack manifests.
