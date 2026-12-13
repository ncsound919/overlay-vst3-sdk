# OPK - Overlay Plugin Kit

OPK is the Overlay plugin SDK: one C++20 core, one parameter/state model, one
React UI bridge, and format adapters. It replaces JUCE and Steinberg boilerplate
in this workspace while reusing the DSP that already exists in the fleet.

Status: **v0.1 scaffold, first plugin working with a React UI, wired into
Gearbase, with VST3, CLAP and AAX adapters**. Windows first. The core and the
analog example build under MinGW GCC and MSVC, `Hello Analog.vst3` passes the
VST3 SDK validator (47/47) and pluginval strictness 5 and 10 including GUI
tests, the CLAP adapter passes a headless host smoke test on both compilers,
and the AAX bundle builds against Avid's SDK with host-free bridge tests. The
React UI runs in an embedded WebView2 with live meters, and build/validation
events are recorded in Gearbase's shared memory. `opk verify` scores the whole
release in one deterministic pass, and `opk new` scaffolds another plugin from
the same schemas. Next: a real-DAW automation pass and porting a real engine. See
[`docs/AUDIT-v0.1.md`](docs/AUDIT-v0.1.md) for the current audit, gaps and
tooling roadmap.

## Decisions

| Decision | Choice |
|---|---|
| First format | VST3 (MIT since VST3 SDK 3.8, Oct 2025) |
| Later format | CLAP through the same core (CLAP is MIT, pure C ABI) |
| Platform | Windows first (WebView2 UI); macOS/Linux when hardware exists |
| Role | Internal SDK and developer product, integrated with Gearbase |
| JUCE | Not used anywhere in OPK |
| Steinberg code | Only inside `adapters/vst3`; `opk_core` stays format-neutral |

The VST3 ABI is the compatibility target, not the SDK. Plugin authors write
OPK; only the adapter knows VST3 exists.

## Architecture

```
React UI (@opk/ui)              WebView2 on Windows
      |  JSON bridge
OPK core    params - state - events - buses - transport
OPK DSP     analog - circuit - vinyl - voices
      |
Format adapters                 VST3 now, CLAP/standalone later
```

## What OPK reuses from the workspace

The goal is to consolidate the best existing engine code, not rewrite it.

| Source | What OPK takes | Why it fits |
|---|---|---|
| `analog/AnalogCore.hpp` | Tolerance, drift, PSU, ladder/OTA filters, VCA, output stage, transformer, tube, opto, FET, vari-mu, BBD | Header-only C++17, no JUCE, allocation-free, deterministic, already vendored across the fleet |
| `shared/synth-foundation` | `ParamMeta`, `SmoothedValue`, `ModMatrix`, `MacroMapper`, `StateMigration`, `MidiUtils`, `AdsrEnvelope`, `Lfo`, `Glide`, `VoiceAllocator` | Exactly OPK's core utilities; C++20, RT-safe, no JUCE |
| `Ambios/ParamModCore.h` | Parameter/modulation core patterns: gestures, routes, lanes, seqlock state, versioned save/load | JUCE-independent, proven in a shipping-style synth |
| `Ambios/{Pad,Granular,Wash}*.h` | Voice engines | JUCE-free engine headers behind a thin shell |
| `VE-1/vinyl-engine` | Vinyl tracing, crackle, transport, RIAA later | JUCE-free C++17 engine with tests |
| `gearbase/dsp/engine` | Circuit/device models (MNA, diodes, transistors, tape, vinyl replay) | C++20, validated against reference corpora |
| `Self-Synth/core` | Generative/music-theory/harness modules where useful | Portable C++20 core; AGPL - licensing decision needed before reuse |
| `shared/chord-engine` | Chord/voice-leading utilities | Shared workspace module |

Vendored code is referenced from its canonical location, never edited in
place. Every adopted module gets a `PROVENANCE.md` entry and a pinned source
path.

## Build (Windows)

Requires CMake 3.24+, Ninja, and a C++20 compiler. The workspace default here is
MinGW g++ from WinLibs; Visual Studio 2022 works from a developer prompt.

```powershell
cmake --preset windows-debug
cmake --build --preset windows-debug
ctest --preset windows-debug
```

Presets cover the tooling matrix (`cmake --list-presets`):

| Preset | What it builds |
|---|---|
| `windows-debug` / `windows-release` | MinGW g++ build + Catch2 tests |
| `windows-msvc-debug` | MSVC build (run from `vcvars64`) |
| `windows-release-bench` | Google Benchmark targets (`opk_benchmarks`) |
| `windows-debug-tracy` | Tracy-instrumented build |
| `windows-clang-asan` / `windows-clang-ubsan` | Clang sanitizer builds (run from `vcvars64`, LLVM on PATH) |
| `windows-clang-fuzz` | libFuzzer target (`opk_state_fuzzer`) |
| `unix-clang-rtsan` | RealtimeSanitizer build (Linux/macOS only; hidden on Windows) |

The fuzz target takes a seed corpus:

```powershell
opk/build/clang-fuzz/fuzz/opk_state_fuzzer.exe opk/fuzz/corpus/state
```

AAX (Pro Tools) is optional and needs the Avid SDK, which is not vendored:

```powershell
cmake --preset windows-msvc-debug `
  -DOPK_BUILD_AAX=ON -DOPK_AAX_SDK_DIR="E:/SDKs/avid/aax-sdk/current"
```

See `opk/adapters/aax/README.md` for licensing, the validator hook, and
PACE signing (requires a physical iLok, so it stays a manual release step).

Dependency scanning uses OSV-Scanner (config in `osv-scanner.toml`):

```powershell
powershell -File opk/tools/scan-deps.ps1
powershell -File opk/tools/scan-deps.ps1 -Sbom sbom.spdx.json
```

Linux-only checks (ASan/UBSan runs, libFuzzer) can run on Kaggle batch
compute; see `kaggle/README.md` for the dataset/kernel push commands.

Workspace paths are CMake cache variables, so a clean checkout can point at
them explicitly:

```powershell
cmake -S opk -B opk/build/debug -G Ninja `
  -DOPK_ANALOG_DIR="E:/VST PLUGINS/analog" `
  -DOPK_SYNTH_FOUNDATION_DIR="E:/VST PLUGINS/shared/synth-foundation"
```

## Layout

```
opk/
  include/opk/        public core headers
  src/                core implementation
  examples/           runnable plugins built on the core
  tests/              core tests (Catch2)
  benchmarks/         Google Benchmark targets
  fuzz/               libFuzzer targets and seed corpus
  tools/              developer scripts (dependency scan)
  adapters/           format adapters (vst3 first)
  ui/                 React UI host and component library
  tools/opk-codegen/  one parameter schema -> C++ / TypeScript / docs
  tools/opk-new/      plugin project generator
  tools/opk-verify/   deterministic release checks, one verdict and score
  plugins/            plugins created by `opk new`
  specs/              module specs
  docs/ADR/           architecture decisions
  CODING_RULES.md
  PROVENANCE.md
  THIRD_PARTY.md
```

## Next slices

1. `adapters/vst3`: VST3 processor/controller over `opk::Plugin`, pluginval clean.
2. Gearbase integration: `.vst3` scan metadata, build/render/validate events.
3. `@opk/ui` + WebView2 host on Windows.
4. Port one real engine (Ambios pad or VE-1 vinyl) onto OPK.
