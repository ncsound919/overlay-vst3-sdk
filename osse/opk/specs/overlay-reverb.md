# Spec: Overlay Reverb port

OPK plugin `plugins/overlay-reverb`, ported from the JUCE plugin at
`E:\VST PLUGINS\Overlay-Reverb`.

## Goal

Move the reverb off JUCE onto `opk::Plugin` with no behaviour loss in the DSP
path: IR convolution, predelay, low/high cut, tilt, modulation, width, output
and dry/wet mix keep their meaning. The `algorithm` switch also runs Nexus
Reverb's eight-line FDN engine, fused from `Nexus-Reverb`.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set and ranges | `overlay_reverb/Source/PluginProcessor.cpp` `makeLayout()` | Re-expressed in `params.json` |
| Signal chain order | `PluginProcessor::processBlock` | Preserved |
| Convolution | `juce::dsp::Convolution` (behaviour reference only) | Reimplemented: zero-latency partitioned convolution, own code |
| Tone filters | `shared/fx/Biquad.h` (RBJ cookbook) | Ported coefficients, own header |
| Modulation LFO | `shared/fx/Lfo.h` (sine mode) | Reimplemented |
| UI layout | `ui-core/src/panels/ReverbPanel.tsx` | Re-expressed as `surface.json` |
| Nexus FDN engine | `Nexus-Reverb/source/nexus-reverb/Source/Dsp/ReverbEngine.h` (via the `nexus-reverb` OPK port) | Vendored as `src/dsp/NexusReverbEngine.h` |

No JUCE code is copied; the JUCE plugin is a behavioural reference.

## Convolution design

- Partition size B is selected by the `quality` parameter (128/256/512).
- Partition 0 (first B IR taps) runs as a direct FIR: zero latency.
- Partitions 1..P-1 run overlap-save with a 2B FFT. The tail for output block
  m is assembled at the end of block m-1, so no sample is delayed.
- The IR is resampled to the host rate at load time (windowed sinc).
- Realtime contract: all buffers are allocated in `prepare`/`loadIr`. The
  convolution engine is published lock-free: the message thread builds a new
  engine and atomically exchanges it in; the audio thread loads it once per
  block and never locks. Retired engines are freed only after the audio epoch
  advances, so the audio thread can never touch a freed engine.

## Parameters

See `params.json`. IDs follow OPK's lowercase schema, so host automation from
the JUCE build does not map one-to-one. The IR file path is persisted in the
state chunk.

`algorithm` selects Convolution (IR path) or Nexus (FDN path). Predelay,
low/high cut, width, mod rate/depth, mix and output are shared; the appended
Nexus controls are space, size, decay, damping, diffusion, early reflections,
stereo offset, three EQ bands and freeze.

## UI

`surface.json` covers the panel controls and adds scope/spectrum/stereo pages.
Its `engineSwitch` binds `algorithm` to two palettes (gold for Convolution,
cyan for Nexus), repainting the badge, panels, knobs and visualizers as the
algorithm changes.

The IR file chooser and IR envelope graph ride on the bridge extension:
- a `file` widget sends an `action`; the VST3 adapter shows the native file
  dialog and forwards the path to `OverlayReverbPlugin::uiAction("loadIr")`;
- an `ir` widget draws the envelope from `uiStateJson()` (also sent in the
  `init` message and refreshed as `plugin.state` after an action).

## Tests

`src/OverlayReverbPluginTests.cpp`: exact short-IR convolution, tail sample
alignment, sub-partition block sizes, deterministic render, audibility,
parameter response, extreme values, state round-trip including the IR path,
and four Nexus cases (finite/audible, determinism, differs from convolution,
state round-trip).
