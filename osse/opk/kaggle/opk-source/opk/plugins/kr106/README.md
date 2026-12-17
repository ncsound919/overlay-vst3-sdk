# KR-106

OPK synth plugin wrapping `KR106DSP<float>` from the Ultramaster KR-106
workspace project (`ultramaster_kr106/Source/DSP/KR106_DSP.h`). Instrument
(no audio input): MIDI notes in, stereo Juno-style poly synth out.

## Engine

- Hardware-level Juno-106 model: digitally clocked DCOs, BBD HPF, IR3109-style
  resonant VCF, ADSR, BBD chorus, PSU/output analog stage.
- 10 voices by default, prepared in `prepare()`; `Reset(sampleRate, blockSize)`
  builds the delay lines, saw tables and buffers off the audio thread.
- `ProcessBlock` zeroes its output buffers and ignores audio input, so the
  adapter only hands it note events and output pointers.
- Note events keep their sample offsets: the block is rendered in segments
  split at each note event.

The engine tree is located with the `OPK_KR106_DIR` CMake cache variable
(default `../../../../ultramaster_kr106`).

## Parameters

`KR106_DSP::SetParam` takes a raw index from an enum local to
`KR106_DSP_SetParam.h`; the adapter mirrors that order in `kDspIndex` with a
comment pointing at the source enum.

| OPK param | `SetParam` index |
|---|---|
| `dco_lfo` | 5 `kDcoLfo` |
| `dco_pwm` | 6 `kDcoPwm` |
| `dco_sub` | 7 `kDcoSub` |
| `hpf` | 9 `kHpfFreq` |
| `vcf_freq` | 10 `kVcfFreq` |
| `vcf_res` | 11 `kVcfRes` |
| `vcf_env` | 12 `kVcfEnv` |
| `vcf_lfo` | 13 `kVcfLfo` |
| `vca_level` | 15 `kVcaLevel` |
| `env_a` | 16 `kEnvA` |
| `env_d` | 17 `kEnvD` |
| `env_s` | 18 `kEnvS` |
| `env_r` | 19 `kEnvR` |
| `chorus` | 27/28 `kChorusI`/`kChorusII` |
| `lfo_rate` | 3 `kLfoRate` |
| `master` | 44 `kMasterVol` |

All values use the hardware slider range 0..1. `SetParam` is called only when
a smoothed value actually changes.

## Build and test

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug --target opk_kr106 opk_kr106_tests
.\build\msvc-debug\plugins\kr106\opk_kr106_tests.exe
```

The VST3 bundle lands in `build/msvc-debug/VST3/Debug/KR-106.vst3`.

## Validation

- VST3 SDK validator: **47/47 passed** (recorded).
- Catch2: 6 cases / 71 assertions, all passed (`opk_kr106_tests.exe`, run
  2026-12-12): determinism, audible note, release after note off, VCF
  response, extreme values, state round-trip.
- pluginval strictness 5 (Debug, in-process): SUCCESS.

## Status

- Not yet: shared UI bundle rebuild (blocked by a TSX error in `opk-ui`),
  AAX build, arpeggiator/MIDI clock, SysEx patch import.
