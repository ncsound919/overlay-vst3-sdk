# OPK v0.1 audit

- Date: 2026-12-11
- Scope: everything under `opk/` except `external/vst3sdk` and `build/`.
- Method: real builds on two compilers, the test suites, cppcheck, and the
  VSTAudit OSS audit toolkit (builtin rules + Semgrep + gitleaks + Trivy +
  Syft + clang-format). No finding below is inferred from a label; each was
  reproduced or read in the code.

## Verdict

The foundation is sound and now produces a **real, conformant VST3 plugin**
that is **wired into Gearbase**: `Hello Analog.vst3` passes the SDK validator
47/47 and pluginval at strictness 5 and 10, and its build/validation events
live in the shared library memory. The remaining P1 gaps are the UI host, the
runtime RT-safety proof and the legal/tooling decisions. The core contracts
are tested, deterministic and compiler-clean on GCC and MSVC.

One Gearbase defect was found and fixed by this integration: VST3
`moduleinfo.json` is JSON5 (trailing commas), which `JSON.parse` rejected,
silently losing every plugin's name/version/vendor. Releases-only plugins also
now report their version.

## Evidence

| Check | Result |
|---|---|
| MinGW GCC 16.2, Debug, `-Wall -Wextra -Wpedantic` | Build clean, **13/13 tests pass** |
| MSVC 19.44, Debug, `/W4 /permissive-` | Build clean, **13/13 tests pass** |
| cppcheck 2.22 (`warning,performance,portability`) | **0 findings** on `src`, `include`, `examples`, `tests` |
| clang-tidy 23.1.6 with `opk/.clang-tidy` | **0 findings** on core sources |
| clang-format 23.1.6 with `opk/.clang-format` | **PASS** (14 core + 5 adapter files formatted) |
| Semgrep (audio plugin rules) | 0 on `src`/`include`; 2 on the example test (float equality, fixed) |
| gitleaks | 0 secrets |
| Trivy / Syft | 0 vulnerabilities / SBOM emitted |
| OSS audit builtin | 3 findings in `src`, 5 in `include`, 10 in `examples` - all triaged below |
| VST3 SDK | v3.8.1, MIT, cloned at `external/vst3sdk` |
| VST3 adapter (MSVC 19.44, Debug and Release) | `Hello Analog.vst3` builds in both |
| VST3 SDK validator | **47 tests passed, 0 failed** (Debug; re-run after formatting) |
| pluginval 2.0 (`--skip-gui-tests`) | **PASS** at strictness 5 and 10 (Debug), **PASS** at 10 (Release) |
| OSS audit `plugin` stage | Debug: **0 failed**, 3 warned (unsigned, debug CRT, dynamic CRT). Release: **0 failed**, 2 warned (unsigned, dynamic CRT). pluginval 5 with `--rtcheck` PASS across 44.1/48/96 kHz and 16-2048 blocks |
| Gearbase wiring | `Releases/Hello Analog` in the shared memory, merged into `last-scan.json` (32 library entries); `opk.build` + `opk.validate` (pluginval 10 PASS) recorded; **34/34 Gearbase tests pass** |
| WebView2 UI host | React bundle (144 KB) embedded and served from memory; editor opens in pluginval with GUI tests enabled; **pluginval 5 and 10 with GUI PASS**; validator still 47/47 |
| Parameter codegen | `params.json` -> C++ registry, TS descriptors, Markdown; `--check` clean; TS/C++ VST3 IDs cross-checked by `static_assert`; VST3 validator 47/47 and pluginval 5 PASS after the switch |
| Meters | Audio-thread atomics -> 30 Hz WebView timer -> per-meter React subscriptions; core tests **15/15**; validator 47/47; pluginval 5/10 GUI PASS |
| Design system | Semantic tokens with `rack`/`tape`/`pitch` themes, SVG knob, toggle, panel and meter; UI bundle 156.9 KB embedded |
| Declarative surface + manifest | `surface.json` validated against the real parameter/meter IDs; `opk-surface.generated.ts` rendered by `Surface.tsx`; `opk-plugin.generated.json` carries canonical SHA-256 hashes of parameters, meters, surface and plugin |
| `opk verify` | **PASS 86/100** (build check skipped): codegen, tests, cppcheck, UI build, bundle, validator 47/47 and pluginval 5/10 all pass; JSON/Markdown reports written |
| Project generator | `opk new "Tone Wheel" --type fx` created `plugins/tone-wheel`, appended its codegen target, regenerated the shared UI registry; the generated plugin passes validator **47/47**, pluginval **10**, and `opk verify` **PASS 86/100** |
| CLAP adapter | `Hello Analog.clap` builds under MinGW and MSVC; the headless host smoke test passes entry/factory/descriptor/init/audio+note ports/params/state/process/teardown |
| AAX adapter | `Hello Analog.aaxplugin` builds against Avid's SDK (local, proprietary); host-free suite **5 test cases / 16 assertions pass**. Loading in Pro Tools needs an iLok and PACE signing - not verified |
| Schema normalisation | `overlay-reverb` parameter IDs were camelCase, violating the permanent-ID rule; renamed to snake_case (`high_cut`, `mod_rate`, ...) and codegen is clean again |
| Surface v2 + typography | 12-column grid, group spans/tones, widget spans and sm/md/lg sizes, `?lab=1` review route, self-hosted Latin woff2 fonts (UI bundle 350 KB); pluginval GUI 5 PASS |
| WebView process isolation | WebView2 user data folder is per process (`...\WebView2\<pid>`), the mitigation for reported multi-DAW WebView2 crashes |
| Widgets + visualizers | Select, XY (dual binding), Keys (wait-free SPSC note queue into the audio thread), Scope/Spectrum/Stereo from a lock-free stereo `opk::Scope`, Response from a lock-free `opk::ResponseCurve`; core tests **17/17**; pluginval GUI 5 PASS |
| Live bridge | Host -> UI `changed` push on the 30 Hz tick; native integration tests with a mock VST3 host **5 cases / 30 assertions** (gesture order, value readback, message-thread and audio-thread automation, init payload); Playwright **10/10** including host-automation updates. A real DAW automation recording remains a manual check |
| Overlay Reverb IR publication | Blocking try-lock + dry fallback replaced by lock-free atomic publication with epoch-based retirement, then by a **background rebuild worker** (the parameter thread only sets a flag; the worker coalesces requests and publishes through the atomic swap). Concurrent rebuild/process stress test; **10 cases / 1104 assertions**; validator 47/47; cppcheck 0 |
| Kaggle compute | Private dataset + script kernel (`kaggle/convolution-bench`): 30 s convolution render at **12.2x realtime** (SSE2) / **12.6x** (AVX2+FMA), and **ASan+UBSan clean** at 2.9x realtime. Confirms the tail is memory-bound (AVX2 only ~3% over SSE2) and gives Linux sanitizer evidence |
| Kaggle sanitizers | **TSan clean** on Overlay Reverb's concurrency stress after fixing a real race (`loadState` wrote `SmoothedValue` from the state thread while `process()` read it). **RTSan NOT RUN**: no Clang in the Kaggle image, Windows targets unsupported |
| CLAP GUI bridge | Shared `opk_webview2` WebView2 host now serves both the VST3 `IPlugView` and the CLAP `clap.gui` extension (MSVC Windows); CLAP audio still builds GUI-less on MinGW; headless CLAP host smoke passes on both |
| Design mode v2 | Live preview of the draft surface, cross-group widget drag, page-title editing, JSON copy/download; Playwright **11/11** |
| Overlay Reverb strictness 10 | **PASS** (twice) with `--timeout-ms 180000`. Fixing the worker exposed two races that pluginval's thread-safety test reproduced: `saveState` read `irPath_` unlocked while `loadState` rewrote it, and the worker's envelope pass indexed the live IR vector with frame counts from its older snapshot (crash stack: `updateIrEnvelope` -> `rebuildEngine` -> `irWorkerLoop`). Both fixed with locked copies and a source-version check. The SDK validator took **74.5 s**, over pluginval's default 30 s per-test budget, hence the raised timeout (now a `--timeout-ms` option on `opk verify`). Optimising the convolution brought it down step by step: float struct-of-arrays spectra + SSE2 + modulo-free ring walk **51.6 s**, runtime-dispatched AVX2 **46.9 s**, AVX2+FMA **42.0 s**, float FFT **37.2 s**, float head FIR with a split contiguous dot product **21.0 s**, two-channel interleaved AVX2 MAC **18.8 s**, packed stereo FFT (one forward and one inverse instead of two each) **18.1 s** (~76% faster overall). Measured on a 2-core i5-7200U laptop CPU, which is why the fixed 30 s budget is tight. AVX2 lives in its own `/arch:AVX2` translation unit and is selected only when CPUID and XGETBV confirm CPU and OS support, so non-AVX2 machines stay on SSE2. The standalone validator now fits in 30 s, but pluginval's in-process validator stage still exceeds its default timeout, so `--timeout-ms` remains documented for this plugin |
| Phase 1 UI complete | Editable value entry, design mode (spans/sizes/add/remove/reorder/live validation/JSON export), **9/9 Playwright interaction tests**, widget/visualizer polish (knob ticks/zero/wheel, meter peak+clip, triggered stereo scope, smoothed spectrum with peak hold, stereo correlation), UI bundle 375 KB; pluginval GUI PASS and `opk verify` PASS 86/100 |
| Overlay Lo-Fi port | JUCE-free re-expression of the 121-parameter degradation chain on `opk::Plugin`: vendored `LoFiDsp` + shine/minimp3 codec + Opus-style PLC, JUCE-free ModDelay/Freeverb/STFT spectral freeze; Catch2 **6 cases / 524 assertions**, VST3 SDK validator **47/47**, pluginval **5 (GUI) and 10 SUCCESS** |
| Overlay Master port | JUCE-free re-expression of the 185-parameter mastering chain on `opk::Plugin`: shared fx DSP (EQ, Dyn EQ, multiband compressor, exciter, imager, maximizer, dither, loudness) vendored, JUCE-free linear-phase FFT EQ and 4x polyphase oversampler; Catch2 **6 cases / 14 assertions**, VST3 SDK validator **47/47**, pluginval **5 (GUI) and 10 SUCCESS** |
| Overlay Delay port | JUCE-free re-expression of the 58-parameter two-stage echo delay on `opk::Plugin`: `DelayDsp`/`EchoEngine` copied and de-JUCE'd, JUCE-free saturator, ChordSync clock, vst-unified stub, tap/half/double actions and the echo-train preview, legacy division migration; Catch2 **9 cases / 536 assertions**, VST3 SDK validator **47/47**, pluginval **5 (GUI) and 10 SUCCESS** |

Reports: `vstaudit/tools/oss-audit/reports/` under `2026-12-11_14-2*-static`,
`..._14-48-20-541-static`, `..._15-29-06-092-plugin` (Debug) and
`..._15-36-52-363-plugin` (Release).

Note: a parallel session added Catch2, Tracy hooks, RTSan/sanitizer presets, a
libFuzzer target, benchmarks, OSV scanning and the `OPK_NONBLOCKING` macro
while this audit was running. This document reflects the merged tree; the
tests above were re-run after the merge.

## Findings

### P0 - none

### P1 - blocks "a real OPK plugin"

| # | Finding | Status |
|---|---|---|
| 1 | ~~No VST3 adapter.~~ The adapter exists: `OpkVst3Processor` wraps any `opk::Plugin`, `Hello Analog.vst3` builds, SDK validator 47/47, pluginval 5/10 PASS. | **Done** |
| 2 | ~~No UI host or `@opk/ui`.~~ WebView2 host, typed bridge, React app and mock bridge exist on Windows; pluginval GUI tests pass. Live bridge E2E and meters remain. | **Mostly done** |
| 3 | ~~No Gearbase integration code.~~ `gearbase/opk.ts` stages builds into `Releases/<Name>/<config>/`, records them in the shared memory, merges them into `last-scan.json`, and logs `opk.build`/`opk.validate`. | **Done** |
| 4 | **RT-safety**: ASan/UBSan clean on the convolution and TSan clean on the reverb's concurrent automation/state/process stress (`kaggle/reverb-sanitizers/RESULTS.md`). RTSan is still unrun: Windows targets are unsupported and the Kaggle image has no Clang. | Partly fixed |
| 5 | **Canonical `analog/AnalogCore.hpp` does not compile** (declaration order). OPK pinned the last known-good copy. | External; flagged |
| 6 | ~~**OPK has no LICENSE.** Required before any distribution.~~ MIT, copyright Overlay365 LLC (`opk/LICENSE`). | **Resolved** |
| 7 | ~~**`Self-Synth/core` is AGPL-3.0.** Reusing it forces an AGPL or relicensing decision.~~ The owner owns the copyright and relicensed the upstream code for OPK on 2026-12-12 (`PROVENANCE.md`). | **Resolved** |
| 8 | ~~**The VST3 SDK is a nested clone**, not a pinned submodule or FetchContent. Fine now, wrong once OPK is versioned.~~ The adapter now falls back to FetchContent pinned at `v3.8.1_build_84` when `OPK_VST3_SDK_DIR` has no SDK, so a clean tree is reproducible; a local path still wins. | **Fixed** |

### P2 - important, not blocking

| # | Finding | Status |
|---|---|---|
| 9 | ~~No parameter display text (`toText`/`fromText`); hosts show raw numbers.~~ `ParamInfo::formatValue/parseValue` now give hosts "On"/"Off", real choice labels and unit-suffixed numbers; both the VST3 and CLAP adapters use them, and codegen fills choice labels from `params.json` or the surface select widget. | **Fixed** |
| 10 | State has a version field but no migration hook wired (`synth_foundation::StateMigration` exists). | Backlog |
| 11 | ~~No modulation core. Ambios `ParamModCore` (routes, lanes, gestures, seqlock) is studied, not adopted.~~ `opk::ModMatrix` now provides RT-safe sources (LFO, macro, sidechain, expression) and routes summed in normalised parameter space; the adapters tick it per block and fold offsets into parameter events. Ambios' lane/gesture model remains a possible extension. | **Fixed** |
| 12 | `Plugin` lacks latency, tail and bypass contracts. `ProcessMode` and `paramValue` were added. | Partly fixed |
| 13 | ~~No 64-bit sample path; the adapter answers `kSample64` with "not supported" and hosts fall back.~~ The adapter accepts `kSample64`, widens host buffers into the float scratch area, processes, and writes back doubles; a test compares the 64-bit path against the native 32-bit engine output. | **Fixed** |
| 14 | ~~Adapter negotiates mono/stereo main bus only; no sidechain or multiple instrument outputs.~~ The core now has a bus contract (`BusInfo`, `AudioBuses`, `Plugin::processBuses`), VST3 and CLAP map every declared bus, and Hello Analog ships a real optional sidechain that keys its filter. Multiple instrument outputs are still open. | **Mostly fixed** |
| 15 | ~~Note/MIDI events are defined but untested by the example.~~ `opk/voice.h` adds `VoiceManager<MaxVoices>` (release tails, sustain/sostenuto, stealing, all-notes-off) on top of `synth_foundation::VoiceAllocator`; core tests and VST3 adapter note-event tests cover the path. | **Fixed** |
| 16 | ~~No preset manager; state is a raw chunk.~~ The plugin's programs are host-visible (`IUnitInfo` program list), `IProgramListData` reads/writes per-program chunks, the selected program is persisted in the adapter state, the UI bridge lists/recalls programs, and user presets save/load to `.opkpreset` files (adapter envelope + plugin unique-id check, UI Load/Save buttons). | **Fixed** |
| 17 | `ParamRegistry::find` is O(n). Fine at 512, but a setup-time hash index is cheap. | Backlog |
| 18 | `ParamInfo` holds `string_view`s with a lifetime requirement - a footgun for plugin authors. | Document / revisit |
| 19 | No CI or coverage. Benchmark target now exists and runs behind a budget gate (`benchmarks/budgets.json` + `benchmarks/baseline.json`, wired into `opk verify`). | Partly fixed |
| 20 | clang-tidy/clang-format had no project config and no compile database. | **Fixed**: `.clang-tidy`, `.clang-format`, exported compile commands; both tools pass |
| 21 | Fuzzing was a deterministic smoke test only. `StateReader` parses untrusted host bytes. | **Fixed**: libFuzzer target (`fuzz/state_fuzz.cpp`) + seed corpus; ran clean (966k execs in 16 s empty, 284k in 11 s with corpus). Deterministic smoke test kept |
| 22 | Sanitizer presets (ASan/UBSan/TSan/RTSan). | **Verified**: ASan and UBSan pass 13/13 tests on Windows-Clang; ASan+UBSan also run clean on the convolution DSP on Kaggle Linux (`kaggle/convolution-bench/RESULTS.md`); TSan preset exists, not yet run; RTSan preset exists for Linux/macOS (Clang 23 cannot build `-fsanitize=realtime` for Windows targets) |
| 23 | Hand-rolled test harness. | **Fixed**: Catch2 v3, 13 tests |
| 24 | No install/export package config (`opk-config.cmake`). | Backlog |
| 25 | ~~`version.h` is manual and can drift from CMake's project version.~~ The top-level CMakeLists fails configuration when `include/opk/version.h` does not match `project(opk VERSION ...)`. | **Fixed** |
| 26 | ~~No VST3 bundle packaging step.~~ `moduleinfo.json`, bundle layout and product/version/vendor metadata are generated and verified by the OSS toolkit. | **Done** |

### P3 - polish

- No CHANGELOG, CONTRIBUTING, Doxygen or CI badges.
- `external/vst3sdk` also checks out `vstgui4`, which OPK does not use.
- `OPK_STATIC_CRT` exists but defaults OFF: VST3 builds use the dynamic CRT to
  match the SDK and most hosts. The "build-dynamic-crt" line is an accepted
  release-policy item, not a defect.
- "dsp-hardcoded-rate" findings in `process.h`, `HelloAnalog.h` and the test
  are defaults/test constants - accepted, now named constants where they are
  product code.

### Triage notes on the builtin scanner

The builtin rules are written for JUCE/VST3 plugins, so three findings do not
apply to a format-neutral core and are requirements for the adapter instead:

- `state-missing`: OPK has `saveState`/`loadState`; the adapter maps them to
  `getState`/`setState`.
- `bus-layout-missing`: `isBusesLayoutSupported` belongs to `adapters/vst3`.
- `dsp-hardcoded-rate`: defaults are fallbacks, not DSP sample-rate choices.

## VST3 adapter notes

The adapter is `OpkVst3Processor` (single component) plus `OpkParameter` and a
per-plugin entry file. It owns one `opk::Plugin` and translates parameter
queues, note/MIDI events, transport and state chunks.

Real defects found and fixed while bringing it up:

| Defect | Symptom | Fix |
|---|---|---|
| 32-bit parameter hash could set bit 31 | SDK validator: "Invalid Id" | Mask to 31 bits, reserve 0 |
| `terminate()` destroyed the OPK instance and stale bindings survived | Validator "Terminate/Initialize" and "Valid State Transition" failed | Keep the instance for the object lifetime; reset bindings; re-register busses/params idempotently |
| Ninja single-config skips the SDK's bundle output dir | `moduleinfotool` could not load the binary | Set `LIBRARY_OUTPUT_DIRECTORY_<CONFIG>` to the bundle contents dir |
| Incremental linking left `.ilk` in the bundle | Stray artifact check | `/INCREMENTAL:NO` |
| `assignAscii` template could not deduce `String128` | MSVC compile error | Take pointer + capacity |

Remaining adapter gaps: no custom view (host generic panel), 32-bit float
only, mono/stereo main bus only (no sidechain or multiple outputs), no
program lists, no bypass parameter, and the Debug build imports the debug CRT
(`ucrtbased.dll`, `MSVCP140D.dll`). Authenticode signing is a release-policy
item, not a code defect.

Static audit of `adapters/vst3` (5 items, triaged):

- `state-missing` and `bus-layout-missing`: false positives. The builtin rules
  look for JUCE names (`getStateInformation`, `isBusesLayoutSupported`); this
  adapter implements the VST3 forms `getState`/`setState` and
  `setBusArrangements`.
- cppcheck `unknownMacro` at `OBJ_METHODS`: the SDK's COM macro cannot be
  resolved without the full SDK configuration.
- `build-warnings-disabled`: fixed by declaring `/W4 /permissive-` (or
  `-Wall -Wextra -Wpedantic`) directly in the adapter's `CMakeLists.txt`.
- `build-dynamic-crt`: accepted for VST3 builds, see above.

## UI host notes

Windows WebView2 host (`ui/host/win`), React app (`ui/packages/opk-ui`):

- One WebView2 environment per process, one controller per view. The user data
  folder is `%LOCALAPPDATA%\Overlay\OPK\WebView2`; COM STA is initialised once.
- The React build is a single 144 KB HTML file embedded at build time as
  adjacent raw-string chunks (MSVC truncates literals above ~16 KB) and loaded
  with `NavigateToString`. No file or network access at runtime; the CSP
  blocks all origins.
- Bridge: `ui.ready`, `param.begin`, `param.set`, `param.end` from the UI;
  `init` from the plugin. WebView2 `PostWebMessageAsJson` carries the native
  side.
- Focus, DPI (`ICoreWebView2Controller3::put_RasterizationScale`) and resize
  are handled. The view keeps itself alive across asynchronous creation so
  the host may release it right after `removed()`.
- Verified by GUI-enabled pluginval 5 and 10 (Editor, open-while-processing,
  editor automation, DPI awareness). A live bridge E2E test is still missing:
  pluginval proves the editor opens and survives, not that a knob moved a
  parameter.

## Gap analysis by layer

| Layer | Present | Missing |
|---|---|---|
| Core | params, stable IDs, events, process context, process mode, versioned CRC state, denormal guard, RT/profile hooks, display text, modulation matrix, bus contract | state migration wiring, latency/tail/bypass contracts |
| DSP | AnalogCore pinned, ladder/VCA/output example, core `VoiceManager` | vinyl, circuit engine, oversampling, FFT, SIMD |
| Adapter | VST3 single-component over any `opk::Plugin`, parameter translation, state mapping, bundle metadata, validator and pluginval clean, 64-bit host buffers, declared multi-bus mapping, host program list | multiple instrument outputs, preset files on disk |
| UI | WebView2 host on Windows, typed bridge, React package, mock bridge, embedded single-file assets | meters, host-to-UI parameter push, preset browser, UI resize, macOS/Linux |
| Integration | spec only | Gearbase events, OSSE render parity, VSTAudit stage, Rack manifest |
| Tooling | CMake presets, GCC + MSVC builds, cppcheck, clang-tidy, clang-format, Semgrep, Catch2, libFuzzer run, benchmark and sanitizer presets, AAX Native bundle + bridge tests | CI, coverage, an RTSan run, AAX host validation + PACE signing |
| Legal | MIT OPK licence, provenance and third-party ledger | analog/synth-foundation third-party licence notes |

## Enhancement backlog

Ordered by value per effort. "Now" means the next working session.

| Priority | Enhancement | Why |
|---|---|---|
| Now | VST3 adapter + HelloAnalog bundle, pluginval 5/10 | Proves the whole stack; unblocks Gearbase/OSSE/VSTAudit — **done** |
| Now | `moduleinfo.json` + bundle packaging | Gearbase reads it; host visibility — **done** |
| Now | `compile_commands.json` + clang-tidy preset | The toolkit can then run real static analysis — **done** |
| Next | WebView2 host + typed bridge + mock bridge | The UI is the product's face — **done** |
| Next | Gearbase events (`opk.build/render/validate`) | Makes OPK part of the shared memory spine — **done** |
| Next | Preset/state manager with migration | The outline's "always load old presets" promise — programs, preset files and state persistence **done**; state migration hook still open |
| Next | Render-hash golden tests | Determinism as a release gate |
| Next | RTSan + ASan/UBSan presets | Proves the audio-thread contract |
| Next | libFuzzer target for `StateReader` | Parses untrusted bytes — **done** |
| Later | Modulation core from Ambios `ParamModCore` | One engine for drift/LFO/macro/routes — `opk::ModMatrix` **done**; Ambios lane/gesture model remains |
| Later | Voice manager + note events | Needed by real instruments — in progress in the shared tree |
| Later | CLAP adapter through `clap-wrapper` | Reach beyond VST3 hosts — CLAP adapter exists; multi-port mapping done |
| Later | OPK headless host for OSSE | Removes the DawDreamer dependency for OPK plugins |
| Later | `opk new` generator | Developer-product ergonomics — **done** |
| Later | Installers, signing, Rack manifest | Distribution — owner decisions (certificate, packaging) |

## OSS tools that improve the SDK

Already available in this workspace (from `audit:doctor`, 16/19 ready):

| Tool | Licence | Use | Priority |
|---|---|---|---|
| pluginval 2.0 | GPL-3.0 | VST3 conformance 5/10 | P1 (adapter) |
| cppcheck 2.22 | GPL-3.0 | static analysis | P1 (in use) |
| Semgrep | LGPL-2.1 | audio/DSP rule scanning | P1 (in use) |
| clang-tidy 23.1.6 | Apache-2.0 (LLVM) | deep C++ checks | P1 (needs compile DB) |
| clang-format 23.1.6 | Apache-2.0 (LLVM) | style gate | P2 |
| gitleaks | MIT | secret scan | P2 (in use) |
| Trivy / Syft | Apache-2.0 | dependency and SBOM | P2 (in use) |
| VST3 SDK validator | MIT | ABI conformance | P1 (adapter) |
| pedalboard render host | GPL-3.0 | real-host render probes | P1 (adapter) |

Recommended additions, each verified for licence at adoption:

| Tool | Licence | Why OPK needs it | Priority |
|---|---|---|---|
| **RealtimeSanitizer (RTSan)** | Apache-2.0 (LLVM) | Catches allocation/locks in `process()` at runtime | P1 - preset `unix-clang-rtsan`; not supported on Windows targets |
| **libFuzzer** / AFL++ | Apache-2.0 / MIT | Fuzz `StateReader` and the bridge parser | P1 - **adopted**: `fuzz/state_fuzz.cpp` + corpus, ran clean |
| **Catch2** or **doctest** | BSL-1.0 / MIT | Real test framework and assertions | P2 - **adopted**: Catch2 v3.8.1 |
| **Google Benchmark** | Apache-2.0 | DSP timing, regression budgets | P2 - **adopted**: `benchmarks/opk_benchmarks.cpp` |
| **Tracy Profiler** | BSD-3 | Audio/UI frame profiling | P2 - **adopted** behind `OPK_ENABLE_TRACY` |
| **CodeQL** | free for OSS | Complementary semantic analysis | P2 |
| **OSV-Scanner** | Apache-2.0 | Dependency vulnerabilities | P2 - **adopted**: v2.7.1, `tools/scan-deps.ps1` + `osv-scanner.toml` |
| **ccache / sccache** | Apache-2.0 | Faster multi-config builds | P3 |
| **CPM.cmake** or vcpkg | MIT | Pin dependencies deterministically | P3 |
| **REUSE / SPDX** | CC0 for headers | Licence hygiene across the tree | P3 |

Recommended additions on the runtime side (not dev tools), all permissive:

| Library | Licence | OPK use |
|---|---|---|
| `webview/webview` | MIT | Reference WebView2/WKWebView/WebKitGTK embedding |
| `nlohmann/json` + `valijson` | MIT / BSD-2 | Bridge messages + JSON-schema validation |
| `moodycamel::ConcurrentQueue` or `rigtorp::SPSCQueue` | BSD-2 / MIT | UI <-> audio transport |
| `chowdsp` DSP modules | BSD-3 | Filters, oversampling utilities |
| `signalsmith-resampler` or `r8brain-free-src` | MIT | Oversampling |
| `pffft` or `kissfft` | BSD-like / BSD-3 | FFT for analysis and convolution |
| `DaisySP` | MIT | Synth building blocks to compare against |
| `xsimd` | BSD-3 | SIMD kernels when needed |
| `dr_libs` | Public domain / MIT-0 | WAV I/O in tests |
| `clap-wrapper` | MIT | VST3/AU/AAX/standalone from CLAP later |
| `clap-validator` | MIT | CLAP conformance later |

## Risks

| Risk | Severity | Mitigation |
|---|---|---|
| VST3 adapter is larger than expected | High | Build the smallest loadable plugin first, then parameter/state parity, then UI |
| WebView UI unstable in DAWs (airspace, focus, per-instance Edge processes) | High | Keep the generic host panel; test in Reaper/Bitwig/FL/Cubase early |
| Two toolchains (MinGW for quick builds, MSVC for VST3) | Medium | Presets per toolchain; CI runs both |
| AGPL contamination from Self-Synth | High | Keep Self-Synth out until the owner decides |
| Format creep (becoming a format vendor) | Medium | ADR 0001: format-neutral core, VST3 adapter only |
| Analog canonical drift | Medium | Fix upstream, re-sync, register OPK in `analog/tools/sync.py` |
| No licence on OPK | High | Owner decision before any release |

## Recommended next three slices

1. **Live-bridge E2E + meters**: prove a knob gesture records as one
   automation gesture in a real host, and push `param.changed`/`meters` from
   the plugin to the UI.
2. **Port a real engine** (VE-1 vinyl or Ambios pad) behind the same adapter,
   with a render hash matched against the existing JUCE build.
3. **Preset/state manager**: named presets on top of the OPK chunk, exposed
   through the UI and Gearbase memory.

## Release build closure (2026-12-13)

The whole fleet now builds and tests in one MSVC Release tree. Two real
blockers were fixed on the way:

- **Embedded UI heap exhaustion (C1060).** The 906 KB React bundle was one
  translation unit of concatenated raw-string literals. `EmbedUi.cmake` now
  spreads it over 16 TUs (joined once at first `bundleHtml()` call); the
  plugin-specific `UI_BUNDLE` path generates and compiles its parts the same
  way.
- **Parallel-build memory pressure.** `windows-msvc-release` is now a real
  preset, capped at 2 parallel jobs: on this 8 GB machine four parallel
  `cl.exe` processes run out of heap (C1060) on MPC-3000 / Self-Synth TUs.

Verification of the closure:

| Check | Result |
|---|---|
| MSVC Release build, all targets | **Complete**: 38 VST3 bundles (37 fleet plugins + Hello Analog), CLAP modules and every test executable |
| `ctest` on the Release tree | **1097/1097 tests pass** |
| `tools/opk-fleet-gate/gate.ts` | Fleet-wide release gate (bundle shape, SDK validator, pluginval 5/10) reusing `tools/opk-verify` |
| pluginval validator flake | An intermittent `0xC0000409` fail-fast in pluginval's embedded validator during long sequential sweeps (seen on Overlay 80 and KR-106, both very large instruments). Not reproducible in isolation: 10+ direct runs and 8/8 exact-sequence reruns pass, and the standalone SDK validator passes 47/47 every time. The gate retries only that external-tool failure once and keeps the first attempt in its report; for the two heavy instruments the retry does not clear it. Open question: whether it predates this tree (run the older `build/msvc-debug` sweep). |
| NC Sound Hub host gate (reported by a parallel session) | Real VST3 host: Tone Wheel passed; Hello Analog with its multi-bus layout passed load, four 512-sample process blocks, state save/restore, bypass/un-bypass and removal (20 assertions, 2 test cases). The remaining `[.vst3]` case needs Chop Station / 808 Designer bundles that the NC tree does not have. |
| Real-DAW automation | `reports/automation-probe-hello-analog.json` and `reports/automation-probe-tone-wheel.json`: automation ramp read back with 0 error and the render differs between ramp/low/high (pass). `reports/lemon-daw-pass.json` rendered a KR-106 cutoff ramp that differs from the flat render, but the host exited `0xC0000409` on both renders, so it is partial evidence, not a clean pass. |
| `opk verify --only/--skip` | Fixed: filters before running a check instead of after |
| vocal-prep resonance test | Heap corruption (`0xC0000374`) root-caused: the test processed a full 512-sample block at offset 47616 of a 48000-sample buffer. The DSP is fine; the test now clamps the last partial block. |

Release decisions now stand as follows: OPK is MIT (Overlay365 LLC),
Self-Synth's AGPL-3.0 upstream code was relicensed for OPK by its owner on
2026-12-12 (see `PROVENANCE.md`), and installer tooling exists at
`tools/opk-installer` (Inno Setup, all-users install, unsigned until an
Authenticode certificate is supplied). The remaining owner item is that
certificate.


## PitchO port (2026-12-15)

`plugins/pitcho` ports the JUCE plugin at `C:\Users\Asus\Downloads\pitch o\PitchO`
onto `opk::Plugin` (slice 1 - see `specs/pitcho.md`). The original JUCE-free DSP
core was adopted unchanged under `src/dsp/`; 78 parameters, versioned state,
meters and note/bend/hold events are wired through OPK.

Evidence: the host-free suite (`src/PitchoPluginTests.cpp`, Catch2, MSVC /W4
clean) passes 11 test cases / 127 assertions covering state round-trip + CRC
rejection, latency (2048 at 48 kHz), octave-up pitch accuracy, harmonizer
note-on audibility, hold, mono-after-stereo blocks, oversized blocks,
non-finite input and choice-index rounding. `bun tools/opk-codegen/codegen.ts --check`
and `bun tools/opk-port-check/check.ts pitcho` pass.

Verified in `build/pitcho-msvc` (Release): `opk_pitcho` builds the VST3 bundle
with the PitchO React UI embedded as a single-file `UI_BUNDLE` (366 KB), and
pluginval 1.0.4 passes strictness 5, strictness 10 (44.1/48/96 kHz, blocks
64/512/2048, rtcheck enabled) and the GUI tests at strictness 5. The UI keeps
its components: `juce-framework-frontend` was replaced by a clean-room relay
shim (`plugins/pitcho/ui/src/opkBridge.ts`) on OPK's bridge protocol, covered by
`ui/tests/bridge.test.ts` (8 cases; 16 UI tests total).

Slice 3 adds the remaining shell features: cross-instance pitch sync
(`src/PitchSync.h`, the original seqlock on raw Win32/POSIX shared memory under
an audio-thread try-lock), MIDI learn (CC map applied on the audio thread and
persisted in the state chunk), A/B compare (two parameter snapshots) and the six
factory programs. The Catch2 suite is now 15 cases / 148 assertions - the A/B
test immediately caught a slot-validity bug in the first implementation. Rebuilt
VST3: pluginval 1.0.4 strictness 5 and 10 SUCCESS again.

A follow-up pass closed the remaining gaps in the framework itself:
`opk::Event` gained a `channel` field (filled by the VST3 and CLAP adapters) so
the MIDI channel filter and MPE per-note bends work; a new
`opk::ParamChangeQueue` (`paramChanges()` on `opk::Plugin`) lets the plugin
report its own audio-thread parameter changes, which the VST3 adapter drains
into `outputParameterChanges` so host automation and the editor follow MIDI
learn; and a coalescing undo/redo stack (600 ms burst window, since OPK has no
gesture boundaries) backs the undo/redo UI actions. The PitchO suite is 17
cases / 158 assertions, and the affected framework suites (`opk_core_tests`,
`opk_vst3_tests`, `opk_hello_analog_tests`) are green. Remaining: quality
changes apply at the next `prepare()` (a plugin cannot suspend its own
processing in VST3).
