# Provenance log

Every module records where its design and code came from. "Own" means written
for OPK; otherwise the source path and pinned identity are listed.

| OPK module | Spec | Sources | Author | Date |
|---|---|---|---|---|
| core/params | `specs/core.md` | `shared/synth-foundation/include/synth_foundation/ParamMeta.h`; `Ambios/ParamModCore.h` (parameter model concepts); own registry design | Terrence | 2026-12 |
| core/state | `specs/core.md` | `shared/synth-foundation/include/synth_foundation/StateMigration.h`; VST3 state-chunk behavior; own binary format (magic, version, CRC-32) | Terrence | 2026-12 |
| core/events | `specs/core.md` | Own design modelled on CLAP/VST3 event delivery | Terrence | 2026-12 |
| core/process | `specs/core.md` | Own design | Terrence | 2026-12 |
| dsp/analog | - | `analog/AnalogCore.hpp` via pinned copy `third_party/analog/AnalogCore.hpp` | Terrence | 2026-12 |
| ui/host/win | `specs/ui-bridge.md` | VST3 `IPlugView`/`IPlugFrame` docs, Microsoft WebView2 docs, own design; workspace WebView behavior patterns from Ambios and Self-Synth (behavior only, no code copied) | Terrence | 2026-12 |
| ui/packages/opk-ui | `specs/ui-bridge.md` | Own React design; Ambios bridge message shape as prior art | Terrence | 2026-12 |
| tools/opk-codegen | `tools/opk-codegen/README.md` | Own design; parameter model from `synth_foundation::ParamMeta`; public docs of JUCE APVTS and CLAP parameter extensions as prior art | Terrence | 2026-12 |
| ui design system | `specs/ui-bridge.md` | Own design; semantic token structure from Pitch-O `ui/src/styles/tokens.css` (Overlay UI protocol); visual language from VE-1 UI and Custom Studio Tape UI; declarative-surface concept from `producer_game/client/packages/vst-ui` | Terrence | 2026-12 |
| tools/opk-verify | - | Own implementation; deterministic harness concept from `producer_game/client/packages/vst-agents` | Terrence | 2026-12 |
| adapters/clap | `specs/vst3-adapter.md` (shared adapter rules) | CLAP 1.2.7 public specification and headers (MIT); own adapter implementation | Terrence | 2026-12 |
| adapters/aax | `adapters/aax/README.md` | Avid AAX SDK interfaces and documentation; own adapter implementation | Terrence | 2026-12 |
| tools/opk-new | - | Own implementation; project-scaffolding concept from `producer_game` `vst3-kit` and `vst-model` | Terrence | 2026-12 |
| plugins/overlay-reverb | `specs/overlay-reverb.md` | Ported from the JUCE plugin `E:\VST PLUGINS\Overlay-Reverb` (behavioural reference, no JUCE code copied); biquad coefficients from `shared/fx/Biquad.h`; convolution reimplemented | Terrence | 2026-12 |
| plugins/overlay-modulator | `specs/overlay-modulator.md` | Ported from the JUCE plugin `E:\VST PLUGINS\Overlay-Modulator` (behavioural reference, no JUCE code copied); LFO/mod-delay behaviour from `shared/fx`; TPT SVF from the published Zavalishin topology | Terrence | 2026-12 |
| plugins/overlay-channel-strip | `specs/overlay-channel-strip.md` | Ported from the JUCE plugin `E:\VST PLUGINS\Overlay-Channel-Strip` (behavioural reference, no JUCE code copied); EQ engine adopted from the newer `C:\Users\Asus\Downloads\Param Eq\dyneq-band` iteration; compressor engine adopted from `C:\Users\Asus\Downloads\SuperComp` | Terrence | 2026-12 |

## Pinned copies

| OPK path | Upstream | SHA-256 | Note |
|---|---|---|---|
| `third_party/analog/AnalogCore.hpp` | `analog/AnalogCore.hpp` (vendored copy in `Ambios/AnalogCore.hpp`) | `D4026605AFB4EF88A5E4F755E28F3AA2230E5D63C70962E9AB26561A40537DB9` | The canonical `analog/AnalogCore.hpp` at SHA-256 `6EF4A55CAFED...` is newer but does not compile: `VoiceDrift`, `Noise` and `OnePoleSmoother` were inserted before `Rng` is declared. Pinned the last known-good copy until the canonical file is fixed and re-synced. |
| `plugins/overlay-channel-strip/src/supercomp/**` | `C:\Users\Asus\Downloads\SuperComp\src\dsp` | `0339AACC1B4E43BB1320424856353FFB2B9BBED78B28D001FE911957F44C9DC6` | Tree hash (relative paths + bytes, excluding the local README). Copied unmodified 2026-12-11; see `src/supercomp/README.md`. |
| `plugins/overlay-channel-strip/src/dyneq/**` | `C:\Users\Asus\Downloads\Param Eq\dyneq-band\include\dyneq` | `CCDC25A12D5F27CF80AEC461EDD74D40770E70F4F7455B9940B287E385D47D81` | Tree hash of the four adopted headers (`Svf.h`, `MatchedBiquad.h`, `DynamicBand.h`, `OversampledSaturator.h`), copied unmodified 2026-12-11. |

## Planned adoptions

| Source | OPK use | Status |
|---|---|---|
| `shared/synth-foundation` | Param utilities, smoothing, mod matrix, voice allocator, ADS R/LFO/glide | Linked in v0.1 |
| `Ambios/ParamModCore.h` | Gesture/route/lane/seqlock patterns for the parameter core | Studied; integration planned |
| `Ambios/{Pad,Granular,Wash}*.h` | Voice engines | Planned |
| `VE-1/vinyl-engine` | Vinyl tracing, crackle, transport | Planned |
| `gearbase/dsp/engine` | Circuit/device models | Planned |
| `Self-Synth/core` | Generative/music modules | Planned; AGPL-3.0 - licensing decision required |
