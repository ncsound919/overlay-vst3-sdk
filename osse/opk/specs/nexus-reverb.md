# Spec: Nexus Reverb port

OPK plugin `plugins/nexus-reverb`, ported from the JUCE plugin at
`E:\VST PLUGINS\Nexus-Reverb\source\nexus-reverb`.

## Goal

Move the Nexus FDN reverb off JUCE onto `opk::Plugin` with no behaviour loss in
the DSP path: eight-line feedback delay network, input diffusion, damping,
early reflections, modulation, tone section, width, dry/wet and output trim
keep their meaning and their parameter ranges.

## Sources

| Piece | Source | Treatment |
|---|---|---|
| Parameter set, ranges, defaults, choices | `Source/PluginProcessor.cpp` `createLayout()` | Re-expressed in `params.json` |
| Signal chain order and per-block settings read | `PluginProcessor::processBlock` / `readSettings()` | Preserved |
| FDN engine | `Source/Dsp/ReverbEngine.h` (`Settings`, `Engine`) | Re-expressed JUCE-free in `src/dsp/ReverbEngine.h`; topology, tuning tables and mapping kept verbatim |
| Delay line, allpass, biquad | workspace shared `csdsp` (`Mixology/source/shared/csdsp/Csdsp.h`) | Re-expressed JUCE-free; RBJ coefficients kept |
| State chunk | `getStateInformation` / `setStateInformation` (magic `NXRB`, version 1, XML body) | Replaced by OPK's versioned CRC chunk (`opk::StateWriter`) |
| UI layout | `NexusReverbUI` WebView assets | Not available in the shipped source tree; `surface.json` reconstructed from the 19 parameters |
| Tests | `tests/NexusTests.cpp` | Re-expressed in Catch2 plus OPK determinism/extremes/state cases |

No JUCE code is copied; the JUCE plugin is a behavioural reference.

## DSP design

`nexus::Engine` is the original eight-line FDN:

- Input predelay per channel (`preL`, `preR`), with the stereo offset applied
  to the right read position.
- Six early-reflection taps read from the predelay lines, weighted `1/(t+2)`.
- Four Schroeder allpass diffusers per channel, feedback `0.62 * diffusion`.
- Eight delay lines with per-mode base times scaled by `size`; Hadamard
  (normalised) mixing; one-pole damping per line; per-line decay gain
  `10^(-3 * lenSec / decay)` (0.9999 when frozen).
- Early reflections added to the wet sum, then per-channel HP/LP/shelf/peak/
  shelf biquads, mid/side width, dry/wet and output gain.

`Settings::equalsForConfig()` gates coefficient rebuilds exactly as in the
original. The engine performs no allocation after `prepare()`; the plugin's
`process()` only reads atomics, runs the engine, publishes meters and scope,
and refreshes the response curve when a tone parameter changed.

## Parameters

See `params.json` (19 parameters). IDs follow OPK's lowercase schema, so host
automation from the JUCE build does not map one-to-one. `mode` is a choice
(0..3), `freeze` is a two-state parameter.

## UI

`surface.json` exposes every control:

- Main: Space (`mode`, `size`, `decay`, `damping`, `predelay`), Character
  (`diffusion`, `early`, `stereo`, `width`), Modulation (`moddepth`,
  `modrate`), Tone (`lowcut`, `highcut`, `eqlow`, `eqmid`, `eqhigh` + response
  curve), Output (`mix`, `output`, `freeze` + meters).
- Analysis: scope, spectrum, stereo.

## Tests

`src/NexusReverbPluginTests.cpp`:

- dry path is bit-transparent at `mix = 0`;
- an impulse produces a tail that decays;
- freeze sustains the tail (tank frozen after excitation);
- state round-trips every parameter;
- large block (16384) stays finite and bounded, mono input works, zero-size
  blocks are safe;
- deterministic render hash across two instances;
- every parameter at min and max stays finite and bounded;
- `mode` changes the render;
- `ParamValue` events drive the plugin;
- the response curve follows the tone section;
- allocation-free steady state (Release/`NDEBUG` builds).
