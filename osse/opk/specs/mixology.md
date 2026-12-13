# Spec: Mixology port

OPK plugin `plugins/mixology`, ported from the JUCE plugin at
`E:\VST PLUGINS\Mixology\source\mixology` (project `Mixology`, version 0.9.0).
Effect: stereo in, stereo out, no MIDI. The plugin is the assistant mix
console's mastering strip plus the assistant's signal-chain engine.

## Goal

Keep Mixology's audio behaviour, parameter surface, assistant logic and
state on `opk::Plugin`:

- every host parameter of the original APVTS layout, in order, with the same
  ranges, defaults and choice lists (lowercase OPK IDs);
- the DSP: peaking EQ, compressor, lookahead limiter, master gain/balance,
  reference A/B monitor, the unified standard layer's observable behaviour,
  and the LUFS / spectrum / onset analysis that feeds the meters;
- the assistant engine: technique library, instrument presets, host
  capability catalogue, chain resolver, mix console, ChordStudio bridge and
  overlay-session writer;
- the declarative UI surface and the plugin/UI bridge (`uiStateJson`,
  `uiAction`);
- state: versioned, checksummed parameter payload plus the reference path.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter layout | `Source/PluginProcessor.cpp::createParameterLayout` | Re-expressed as `params.json` (20 parameters, same order/ranges/defaults/choices) |
| Process loop | `MixologyProcessor::processBlock`, `mixReference`, `processUniLayer` | Re-expressed on `opk::Plugin::process` |
| EQ / compressor / limiter / LUFS / spectrum / onset | `Source/Dsp/*.{h,cpp}` | Reused; only the `juce::ScopedNoDenormals` include and `juce::jmax/jmin` were replaced (their algorithms are untouched) |
| Reference player | `Source/Dsp/ReferencePlayer.h` | Re-expressed JUCE-free; lock replaced by a hazard-pointer swap |
| Assistant engine | `Source/Engine/*`, `Source/Data/*` | Copied unmodified except the overlay-session JSON writer |
| Overlay session writer | `Source/Engine/OverlaySessionWriter.cpp` | Same document structure and mapping; `juce::var` replaced by `mixology::json::Value` |
| State | `getStateInformation`/`setStateInformation` + `suite::StateBlob` (`MIXO`, version 1, binary XML) | OPK payload: parameter count, (stable ID, normalised value) pairs, reference path |
| UI | `PluginEditor.cpp` + WebView console (`src/App.tsx`, `MixController.tsx`, `PocketMixer.tsx`, `BridgePanel.tsx`) | `surface.json` for the shared OPK React UI; assistant actions through `uiAction`/`uiStateJson` |
| Tests | `tests/MixologyTests.cpp` | Re-expressed in Catch2 plus OPK cases |

No JUCE code is copied. The non-UI source is C++20 and JUCE-free apart from
the includes noted above.

## Engine reuse

The fleet already carries JUCE-free engines for dynamics and EQ
(`plugins/overlay-channel-strip/src/supercomp` and `.../dyneq`). They were not
adopted here: Mixology's dynamics are a plain feed-forward compressor whose
exact envelope, threshold and ratio behaviour the original tests pin, and its
EQ is a single RBJ peaking band - SuperComp and dyneq are different circuit
models with their own parameter surfaces and would change the sound. Mixology's
own DSP is already JUCE-free, so rule 5 (reuse before rewrite) is satisfied by
reusing it, and the WAV decoder is adopted from the same fleet
(`plugins/chop-station/src/chop/WavFile.h`).

## Parameter layout

The original `createParameterLayout` has 20 parameters. Order, ranges,
defaults and choices are preserved; IDs are already lowercase except the
`uni*` block, renamed to snake_case.

| # | Original ID | OPK ID | Name | Range | Default | Unit | Kind |
|---|---|---|---|---|---|---|---|
| 1 | `eq_freq` | `eq_freq` | EQ Freq | 20..20000 (skew 0.3) | 1000 | Hz | continuous |
| 2 | `eq_gain` | `eq_gain` | EQ Gain | -18..18 | 0 | dB | continuous |
| 3 | `eq_q` | `eq_q` | EQ Q | 0.1..10 | 1.4 | - | continuous |
| 4 | `comp_threshold` | `comp_threshold` | Comp Threshold | -60..0 | -18 | dB | continuous |
| 5 | `comp_ratio` | `comp_ratio` | Comp Ratio | 1..20 | 1 | - | continuous |
| 6 | `comp_attack` | `comp_attack` | Comp Attack | 0.1..100 | 10 | ms | continuous |
| 7 | `comp_release` | `comp_release` | Comp Release | 10..1000 | 100 | ms | continuous |
| 8 | `comp_makeup` | `comp_makeup` | Comp Makeup | 0..24 | 0 | dB | continuous |
| 9 | `limit_ceiling` | `limit_ceiling` | Limiter Ceiling | -24..0 | -0.1 | dB | continuous |
| 10 | `limit_lookahead` | `limit_lookahead` | Limiter Lookahead | 0.1..20 | 5 | ms | continuous |
| 11 | `ab_source` | `ab_source` | B / Reference | Off, On | Off | - | choice |
| 12 | `ab_match` | `ab_match` | Match Loudness | Off, On | Off | - | choice |
| 13 | `ab_ref_gain` | `ab_ref_gain` | Reference Gain | -24..24 | 0 | dB | continuous |
| 14 | `master` | `master` | Master | -24..12 | 0 | dB | continuous |
| 15 | `pan` | `pan` | Pan | -1..1 | 0 | - | continuous |
| 16 | `autonomy_mode` | `autonomy_mode` | Autonomy Mode | Assistant, Full Auto | Assistant | - | choice |
| 17 | `bypass` | `bypass` | Bypass | Off, On | Off | - | choice |
| 18 | `uniMix` | `uni_mix` | Uni Mix | 0..100 | 100 | % | continuous |
| 19 | `uniOversample` | `uni_oversample` | Uni Oversample | 1x, 2x, 4x | 1x | - | choice |
| 20 | `uniAutogain` | `uni_autogain` | Uni Auto Gain | Off, On | On | - | choice |

`eq_freq` keeps its JUCE interval of 1 Hz as a spec note only: OPK has no step
field, and host automation is continuous in plain units. `skew` is UI metadata
(OPK normalisation is linear).

Meters (25): `out.l`, `out.r`, `lufs.momentary`, `lufs.shortterm`,
`lufs.integrated`, `true_peak`, `centroid`, `bpm`, `gain_reduction`,
`band.0`..`band.15`.

## Process loop

`MixologyPlugin::process` on the audio thread:

1. `rt::ScopedNoDenormals`.
2. `ParamValue` events -> atomic plain targets (`paramChanged` is the same
   store on the message thread). Parameters are consumed at block start, like
   the original APVTS reads.
3. `bypass` on: return, leaving the buffer bit-identical.
4. Block-rate program update: EQ coefficients when freq/gain/Q moved;
   compressor `configure()` when any of its five parameters moved; limiter
   ceiling and lookahead; master gain and pan targets (linear ramps).
5. Per sample: EQ -> compressor -> master gain x balance gains.
6. Lookahead limiter (stereo-linked instant attack, exponential release).
7. Reference A/B mix: crossfade A/B, level match, latency-aligned.
8. Fixed-latency pad: delays by `maxLookahead - lookahead`.
9. Unified standard layer: DC blocker and dry/wet mix.
10. Analysis: streaming LUFS/true peak, 4096-point FFT every 4th block,
    onset/BPM.
11. Publish meters, write the stereo scope, refresh the EQ response curve.

## DSP

- **EQ**: one RBJ peaking biquad per channel, Direct Form II transposed,
  coefficients recomputed only when a parameter moves. The response
  (`opk::ResponseCurve`, 48 log-spaced points 20 Hz..20 kHz) is the analytic
  magnitude of the same coefficients.
- **Compressor**: feed-forward, exact threshold/ratio/attack/release/makeup,
  per-sample envelope with attack/release coefficients, unity-ratio fast path.
- **Limiter**: delayed main path + peak detector over both the incoming and
  the delayed sample; instant attack, exponential release, structural ceiling
  guarantee. The delay line is allocated once for the maximum lookahead and
  the active lookahead is a read offset, so the parameter never allocates on
  the audio thread.
- **Reference**: WAV decoded on the message thread into an immutable
  `ReferenceData`; the message thread publishes it with an atomic exchange and
  frees the previous buffer only when no block is reading it (hazard pointer).
  The audio thread interpolates from the file rate to the host rate, delays by
  the limiter lookahead, applies reference gain and optional loudness match,
  and crossfades with `cos/sin` over a 10 ms linear ramp.
- **Unified layer**: the source workspace's `vst-unified` is a stub
  (`VstUnified.h`): empty FX registry, passthrough auto-gain and oversampler.
  What is observable is the DC blocker (`y = x - x1 + 0.995 y1`) and the
  dry/wet mix; those are ported. `uni_oversample` and `uni_autogain` keep
  their stored values but have no audible effect in the source either.
- **Analysis**: BS.1770-4 K-weighting (exact 48 kHz tables, RBJ design at other
  rates), gated block energies in a preallocated ring, Blackman-Harris FFT
  spectrum with 16 log bands and a power centroid, energy-flux onsets with a
  median-interval tempo estimate.

## Latency

The limiter adds its lookahead. OPK's adapter has no latency-change
notification, so the plugin reports a fixed latency equal to the maximum
lookahead (20 ms) and pads the output to it; host PDC is constant. At 48 kHz
that is 960 samples.

## Assistant engine

- `TechniqueLibrary` - 22 techniques, 9 modules, bus names and ordering
  weights.
- `InstrumentPresets` - 6 instrument presets with body resonance and
  masking-danger bands.
- `ChordStudioCapabilities` - the six Overlay FX plugins, six headless agent
  commands, 13 mixer routes, host limits and duck defaults.
- `ChainResolver` - dedupes shared techniques, resolves ordering/masking/
  philosophy/phase conflicts, audits gain staging, emits host commands and
  bounded masking dips.
- `MixConsole` - mute/solo summing with constant-power pan.
- `ChordStudioBridge` - message-thread outbound command queue, disabled by
  default.
- `OverlaySessionWriter` - maps resolved techniques onto real Overlay FX
  inserts and builds the `chordstudio.overlay-session/v1` document.

## UI

`surface.json` (`opk.ui/2`, rack theme, 12 columns) covers all 20 parameters
on five pages:

- **Console**: Equalizer (with the response curve), Dynamics, Limiter, Output.
- **Reference**: A/B source, match, reference gain, load/clear actions, levels.
- **Analysis**: scope, spectrum, stereo, loudness/tempo meters, 16 spectrum
  bands, output meters.
- **Assistant**: autonomy mode, plan actions (apply/revert/measure), proposal
  target (EQ).
- **Utility**: the standard layer and the automation panel.

The original console is a bespoke React app; the declarative surface carries
everything OPK can render, and `uiStateJson`/`uiAction` carry the assistant's
dynamic parts. `uiAction` verbs: `load_reference` (file), `clear_reference`,
`apply_plan`, `revert_plan`, `measure`, `apply_proposal:<id>`,
`skip_proposal:<id>`.

## State

OPK payload (inside the adapter's CRC envelope):

```
u32 count | count x (u64 stableId, f32 normalised) | string referencePath
```

- Unknown parameter IDs are ignored; missing ones keep their current value.
- `count` is bounded by `kMaxParams`; every read is bounds-checked.
- A non-empty reference path reloads the WAV when the file exists.
- The assistant's plan and proposal statuses are UI-session state and are not
  persisted (the original kept them in the APVTS tree).
- The original `MIXO` + binary-XML blob is not readable through the OPK
  adapter; old sessions must be re-saved after importing their parameter
  values.

## Threading and real-time safety

- Parameters cross the thread boundary as atomics; `paramChanged` is the only
  host path.
- The reference buffer is immutable after publication; the audio thread does
  two atomic loads and never locks or waits.
- All buffers (limiter delay, pad, scratch, analysis rings) are allocated in
  `prepare`, not in `process`.
- The assistant, WAV decoding and JSON writing are message-thread only.

## Deviations

| Original | Port | Why |
|---|---|---|
| Latency = current lookahead | Fixed = maximum lookahead, padded | No latency-change notification path in the adapter |
| Analysis only with the editor open | Always | No editor-presence signal; meters are lock-free |
| Unified layer only with the editor open | Always | Same |
| `juce::AudioFormatManager` (wav/aif/flac/mp3) | WAV only, 16.7 M frame cap | No audio-format dependency in OPK |
| Reference spin lock (try-lock on audio thread) | Hazard-pointer swap | OPK RT rule |
| Editor proposal pair (808 source, lead sibling) never yielded a dip | Lead source, 808 sibling | The library's overlap rule; makes the proposal real |

## Tests

`src/MixologyPluginTests.cpp`, Catch2, 23 cases / 377 assertions:

- The original suite: BS.1770 anchors, limiter delay and ceiling, compressor,
  biquad magnitude, NaN/Inf guards, mix console, resolver conflicts and dips,
  capability catalogue, overlay session (real plugins, 808 duck), the
  ChordStudio bridge, bypass transparency, state round-trip and the
  reference A/B path.
- OPK additions: parameter registry vs the generated schema, deterministic
  render hash, every parameter at min and max, fixed latency and impulse
  alignment, mono input, meters/response publication, EQ response tracking,
  zero heap allocations in steady-state `process`, WAV reference loading and
  UI action/state round-trip.

## Build and verify

From the OPK root in a `vcvars64` shell:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_mixology opk_mixology_tests --parallel 1
.\build\msvc-debug\plugins\mixology\opk_mixology_tests.exe
& 'E:\VST PLUGINS\tools\pluginval\pluginval.exe' --strictness-level 5 --validate-in-process 'E:\VST PLUGINS\osse\opk\build\msvc-debug\VST3\Debug\Mixology.vst3'
```

Results: Catch2 23/23 cases pass (twice), pluginval strictness 5 **SUCCESS**,
`opk-port-check mixology` **PASS**.
