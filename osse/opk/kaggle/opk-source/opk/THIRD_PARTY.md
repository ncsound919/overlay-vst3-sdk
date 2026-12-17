# Third-party components

Only permissive licences (MIT, BSD, ISC, zlib, public domain) may be added.
Record every component here with its version and licence.

| Component | Version | Licence | Where used |
|---|---|---|---|
| `synth-foundation` (workspace) | local | No LICENSE file in the repo - owner decision required | `opk_core` utilities |
| `AnalogCore` (workspace) | pinned copy | No LICENSE file in the source repo - owner decision required | `opk_analog`, DSP |
| Steinberg VST3 SDK | 3.8.1 (tag `v3.8.1_build_84`) | MIT (since Oct 2025) | `adapters/vst3` only |
| CLAP headers | 1.2.7 | MIT | `adapters/clap` (pinned at `external/clap`) |
| Microsoft WebView2 SDK | 1.0.3485.44 | Microsoft terms | Shared `ui/host/win` (VST3 + CLAP GUI) |
| Avid AAX SDK | developer-supplied | Avid AAX agreement or GPLv3 | `adapters/aax` only; kept at `external/aaxsdk`, never redistributed by OPK |
| WebView2 SDK | 1.0.3485.44 | Microsoft redistributable terms | UI host on Windows |
| `nlohmann/json` | 3.11.3 | MIT | UI bridge in the VST3 adapter |
| React / React DOM | 18.3.1 | MIT | `@opk/ui` |
| Vite, plugin-react, vite-plugin-singlefile, TypeScript | per `opk-ui/package.json` | MIT | UI build only |
| `@playwright/test` | 1.65.1 | Apache-2.0 | UI interaction tests only |
| `@fontsource/inter`, `jetbrains-mono`, `barlow-condensed` | 5.3.x | MIT packages; fonts under OFL-1.1 | Embedded Latin woff2 subsets in `@opk/ui` |

**Not used:** JUCE (AGPLv3/commercial).

## Notes

- VST3 is MIT now, but OPK keeps it behind the adapter so the core does not
  depend on it.
- `synth-foundation` and `analog` are the owner's own workspace projects; the
  missing LICENSE files are an open decision, not a granted licence.
- `Self-Synth/core` is AGPL-3.0-or-later. It is not part of OPK until the
  owner decides that the AGPL terms are acceptable or relicenses it.
