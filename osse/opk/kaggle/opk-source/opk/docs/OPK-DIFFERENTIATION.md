# OPK vs JUCE and the VST3 SDK

- Date: 2026-12-11
- Method: public documentation, release notes, vendor pages and public forum
  discussion only. No JUCE source was opened (OPK clean-room rule). VST3 is
  MIT and may be read freely; this document cites its published docs.

## 1. What each one actually is

| | JUCE | VST3 SDK | OPK |
|---|---|---|---|
| Scope | Full application framework: plugins, GUIs, audio devices, file formats, MIDI, graphics, DSP | The plugin ABI + host/plugin helper classes + validator + hosting examples | Plugin SDK: core model, DSP layer, UI bridge, format adapters, ecosystem tooling |
| Language | C++ (C++17/20) | C++ (COM-style ABI) | C++20 core, TypeScript UI |
| Licence | AGPLv3 or commercial | MIT since 3.8 (Oct 2025) | Not chosen yet |
| Formats | VST3, AUv2/v3, AAX, LV2, standalone (CLAP via third-party) | VST3 itself; AU/AAX via wrappers | VST3 now; CLAP later through the same core |
| Platforms | Windows, macOS, Linux, iOS, Android | Windows, macOS, Linux | Windows now |

## 2. Where JUCE is strong

- Enormous surface area: widgets, fonts, graphics, audio device I/O, file
  formats, MIDI files, video, networking, JSON/XML, unit tests, app lifecycle.
- Plugin wrappers for every commercial format, including AUv3, AAX and
  standalone, so one `AudioProcessor` ships everywhere.
- JUCE 8/9 added the things plugin developers were asking for: WebView-based
  UIs, a Direct2D renderer on Windows, an animation framework, a rewritten
  Unicode text renderer, a faster JavaScript interpreter, Windows ARM, MIDI
  2.0 preview work and an included AAX SDK.
- The largest learning material and community in audio development.

## 3. Where VST3 is strong

- Universal DAW support and the official ABI every host implements.
- A split processor/controller architecture, sample-accurate parameter
  changes, silence flags, note expression, a real validator and hosting
  examples.
- MIT now, so the ABI and helpers are free to use, study and embed.
- A documented module architecture (`moduleinfo.json`, bundle layout,
  compatibility metadata).

## 4. Where developers actually hurt (public complaints)

| Complaint | Evidence | Who it affects |
|---|---|---|
| Licensing friction and cost | JUCE's own EULA forum threads and the AGPL/commercial split are recurring community themes | JUCE users |
| VST3 is intimidating and boilerplate-heavy | Steinberg forum: "the VST3 SDK is a bit intimidating for newcomers"; COM-style interfaces and `queryInterface`/refcounting | VST3 authors |
| Docs are the SDK | Steinberg forum: "I would have preferred a clear API description... I had to read code from the SDK to understand" | VST3 authors |
| Framework hides format advantages | KVR: JUCE-built plugins are "dumbed down internally to a VST2-style threading model" regardless of output format | JUCE plugin authors |
| Web UI glue is still yours | JUCE 8 gives a WebView, but the bridge, asset serving, dev server and typing remain application work | JUCE web-UI authors |
| Split component/controller confuses | VST3's separation is powerful but the single-component recombination exists precisely because it is hard | VST3 authors |
| No measurement or release evidence | pluginval and third-party analyzers are separate tools; neither framework measures its own output | Everyone |

## 5. Where OPK can genuinely win

These are ordered by how hard they are to copy.

### 5.1 One parameter schema is the source of truth (implemented v0.1)

Today a plugin developer declares a parameter 5-7 times: the C++ parameter
object, the VST3 ID, the UI control, the preset key, the host display string,
the docs and the manifest. JUCE's `AudioProcessorValueTreeState` and VST3's
`Parameter` each solve part of it; none generates the whole chain.

**OPK move:** a single `params.yaml` (or C++ constexpr table) generates:

- `opk::ParamRegistry` C++ registration,
- stable string IDs and VST3 31-bit IDs (with collision checks),
- TypeScript types and `@opk/ui` control descriptors,
- preset keys and state migration entries,
- `moduleinfo.json` metadata and docs tables.

**Why it is hard to copy:** it is a product decision across SDK, UI, state and
tooling, not a library feature. **Effort:** medium.

**OPK v0.1:** `tools/opk-codegen` reads `examples/hello_analog/params.json`
and emits the C++ registry, TypeScript descriptors and a Markdown reference;
`--check` fails on drift, and a `static_assert` in the VST3 entry proves the TS
and C++ VST3 IDs agree. Preset keys are the same IDs by construction.

### 5.2 Web UI as a first-class, typed subsystem

JUCE 8 added a WebView; the bridge is still untyped `var` events. OPK already
ships a typed JSON protocol, a mock bridge for browser development, CSP-locked
in-memory assets and a shared WebView2 environment.

**OPK move:** finish the loop - generated TS types from 5.1, `param.changed` and
meter pushes, a component library (knob, slider, toggle, XY pad, envelope
editor, preset browser), Playwright tests against the mock bridge and a live
bridge E2E. **Why it matters:** web-UI plugin development is where JUCE users
still write the most glue. **Effort:** medium-high.

**OPK v0.1:** typed bridge with mock mode, live meters (atomic audio-thread
publish -> 30 Hz WebView timer -> per-meter React subscriptions), a semantic
token system with three instrument themes (`rack`, `tape`, `pitch`), and SVG
knob/toggle/panel/meter components. Still missing: `param.changed` push, XY/
envelope/preset widgets, Playwright coverage and the live E2E.

### 5.3 Evidence-native releases

No framework ships with its own auditor. OPK lives inside VSTAudit, Gearbase and
OSSE, which already measure, repair and remember.

**OPK move:** `opk audit` runs pluginval 5/10, the VST3 validator, render-hash
determinism, RT-safety checks and the OSS static rules, then writes a signed
evidence bundle into Gearbase memory. A release is "OPK verified" only when the
evidence exists and re-verifies. **Why it is hard to copy:** it needs the
measurement corpus and the repair loop, which are workspace assets. **Effort:**
medium (most parts exist).

### 5.4 Format-neutral core

VST3 is a C++ COM-style ABI; CLAP is a C ABI with extensions. JUCE normalises
everything to a VST2-shaped model. OPK's core is already independent of both.

**OPK move:** keep `opk::Plugin` semantic, add CLAP as the second adapter, and
let OPK-native-only features (polyphonic modulation, note expression, per-note
events) be expressed in the core and degraded explicitly per adapter. **Why it
matters:** a plugin cannot behave differently per format by accident.
**Effort:** medium.

**OPK v0.1:** the CLAP adapter exists (same `opk::Plugin`, C ABI, params,
state, note ports, transport) and passes a headless host smoke test on MinGW
and MSVC; an AAX adapter builds against Avid's SDK with host-free tests. The
core stays format-neutral: VST3, CLAP and AAX are all adapters.

### 5.5 The DSP is already measured and analog-aware

The workspace has AnalogCore (tolerance, drift, PSU, ladder/OTA, VCA,
transformers, tube, opto, FET, vari-mu, BBD), a C++20 circuit/device engine
validated against corpora, a vinyl tracing engine and Ambios' pad/granular/wash
engines - all JUCE-free.

**OPK move:** make "analog by default" the SDK's identity: one character layer,
one circuit engine, one measurement harness, with known-answer vectors for
every block. **Why it is hard to copy:** years of device modeling and
calibration. **Effort:** integration, mostly reuse.

### 5.6 Gearbase/OSSE as the native ecosystem

JUCE and VST3 stop at the plugin boundary. OPK has a library manager, a memory
spine, a preset designer and a repair pipeline.

**OPK move:** OPK plugins emit build/render/validate/design events; OSSE
designs presets against the real manifest; Gearbase remembers every build by
SHA-256; Rack distributes signed manifests. **Why it is hard to copy:** it is a
whole product loop, not an SDK feature. **Effort:** low-medium (the wiring now
exists for build/validate).

### 5.7 Agent-native SDK

The 2026 differentiator no incumbent has: an SDK that coding agents can drive
reliably.

**OPK move:** JSON schemas for every artifact, deterministic CLI verbs
(`opk new`, `opk build`, `opk render --hash`, `opk audit`, `opk doctor`), an MCP
server exposing project state and safe actions, and machine-readable errors.
**Why it matters:** the market now includes AI-assisted plugin makers, and a
predictable agent interface is a distribution channel. **Effort:** medium.

**OPK v0.1:** `opk verify` runs codegen drift, tests, cppcheck, bundle shape,
the VST3 validator and pluginval 5/10 as one deterministic pass with a single
verdict and score, and can emit JSON/Markdown reports.

### 5.8 RT-safety as a type-level contract

`OPK_NONBLOCKING`, fixed-capacity audio containers, atomics/seqlock only, and
RTSan presets make the audio-thread contract checkable rather than aspirational.
JUCE and VST3 both leave this to discipline and external tools. **Effort:** low
(mostly present).

### 5.9 A permissive, dependency-light core

OPK can be MIT/ISC with no framework lock-in, while still shipping VST3 via an
adapter. JUCE requires AGPL or payment; VST3 is MIT but C++-COM-shaped. OPK's
core is a small, readable C++20 API. **Effort:** a licence decision.

## 6. Where OPK is still behind (honest)

| Area | JUCE / VST3 | OPK today |
|---|---|---|
| Host coverage | All DAWs, all formats | VST3 on Windows only |
| Platforms | Win/mac/Linux/iOS/Android | Windows |
| UI toolkit | Full widget set, animation, accessibility | 4 knobs, no meters or presets |
| DSP library | Broad, mature | One example, but harvestable |
| MIDI/expression | Note expression, MIDI 2.0 work | Note on/off only, untested |
| Buses/latency | Sidechain, multiple outputs, latency/tail | Main bus, zero latency |
| Sample sizes | 32/64-bit | 32-bit |
| Presets | Built-in preset systems | Raw state chunk only |
| Docs/community | Huge | Specs and ADRs only |
| Support | Commercial support | None |
| Testing at scale | Decades of host quirks | Validator + pluginval clean |

OPK should not try to out-JUCE JUCE on general application breadth. It wins by
being the best *plugin-specific, evidence-backed, web-UI-native, analog-aware,
Gearbase-integrated* SDK.

## 7. Prioritized roadmap

| Priority | Item | Why |
|---|---|---|
| 1 | ~~Parameter schema -> codegen (5.1)~~ | **Done v0.1**: C++/TS/MD generated, drift-checked |
| 2 | Live bridge E2E + meters (5.2) | Completes the UI story |
| 3 | `opk audit` evidence bundle (5.3) | Unique, mostly existing |
| 4 | Port VE-1 or Ambios onto OPK (5.5) | Proves the SDK on real DSP |
| 5 | CLAP adapter (5.4) | C ABI, non-Steinberg path |
| 6 | `opk new` + `opk doctor` + MCP (5.7) | Agent-native developer product |
| 7 | Preset/state manager with migration | The promise the outline made |
| 8 | macOS/Linux UI transports | When hardware exists |

## 8. Sources

- JUCE: juce.com "What's new in JUCE 8", Q1/Q3 2025 roadmap updates, Direct2D
  feature overview, LICENSE.md, JUCE forum licensing threads.
- VST3: steinbergmedia VST3 developer portal (module architecture, bundle
  layout, ModuleInfo), VST3 SDK README, Steinberg forum "Thoughts on
  Steinberg's VST SDK", Steinberg 3.8 MIT announcement coverage (CDM, KVR,
  Libre Arts).
- CLAP: cleveraudio.org, free-audio/clap README, clap-wrapper README.
- Community comparisons: KVR "VST3 vs CLAP", Sonore framework comparison,
  Tonalux JUCE 8 evolution article.
