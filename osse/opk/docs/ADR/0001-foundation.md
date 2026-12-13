# ADR 0001 - OPK foundation: VST3-first, Windows-first, format-neutral core

- Status: accepted
- Date: 2026-12-11
- Supersedes: the OPK outline's "built on the Steinberg VST3 SDK" framing

## Context

OPK is a new SDK for the Overlay plugin ecosystem. The original outline built
directly on the Steinberg VST3 SDK and targeted VST3, AU and CLAP. The pivot
asks for a self-contained ecosystem: our own SDK, integrated with Gearbase,
OSSE and VSTAudit, reusing the best engines already in the plugin fleet.

Constraints found in the workspace:

- Gearbase scans `.vst3` bundles and `.clap` files; OSSE renders through
  DawDreamer, which hosts VST2/VST3/AU but **not CLAP**.
- VSTAudit runs pluginval, which is VST3/AU/VST only; clap-validator is a
  separate tool.
- Most engine code in the fleet is already JUCE-free: AnalogCore,
  synth-foundation, VE-1 vinyl engine, Ambios engine headers, the Gearbase
  circuit engine.
- The only Windows toolchain on PATH is MinGW g++ (GCC 16.2); Visual Studio
  2022 is installed.

## Decision

1. **VST3 is the first output format.** CLAP comes later through the same
   core. VST3 is MIT since SDK 3.8 (Oct 2025), so there is no licence reason
   to avoid the ABI.
2. **Windows is the first platform.** WebView2 for UI. macOS/Linux when
   hardware exists.
3. **OPK is an internal SDK and developer product**, integrated with
   Gearbase rather than a standalone format company.
4. **`opk_core` is format-neutral.** Steinberg headers appear only in
   `adapters/vst3`. Plugin authors never see VST3.
5. **Reuse the fleet engines.** OPK consolidates existing JUCE-free DSP and
   utilities instead of writing them again. Vendored code is pinned, hashed
   and recorded in `PROVENANCE.md`.

## Consequences

- The existing OSSE/Gearbase/VSTAudit loop keeps working on day one: an OPK
  build is a `.vst3` bundle, so manifests, renders, pluginval and Gearbase's
  scan/compare/upgrade all apply unchanged.
- CLAP can be added later without touching plugin code, because the core is
  format-neutral.
- "Self-contained" is achieved at the SDK/DSP/UI/tooling layer now, and at
  the format layer only if we later decide to own an ABI.
- The VST3 adapter is the only place that carries Steinberg surface area.
  It is a deliberate, isolated dependency, not an identity.

## Alternatives considered

| Alternative | Why not now |
|---|---|
| CLAP-first | OSSE cannot render CLAP and VSTAudit's pluginval path is VST3; integration cost is immediate |
| Fully OPK-owned ABI + host | 12-24 months of format/host infrastructure before a single plugin ships; DAWs still need adapters |
| Stay on JUCE | Defeats the pivot; AGPL/commercial licence; no Gearbase-native integration |
| Rust rewrite | Would discard the C++20 DSP already validated in the fleet |

## Follow-up

- `adapters/vst3` slice: processor/controller over `opk::Plugin`, pluginval
  strictness 5 and 10 clean.
- Gearbase events for OPK build/render/validate.
- React UI host on WebView2.
- Re-sync AnalogCore once the canonical `analog/AnalogCore.hpp` compiles.
