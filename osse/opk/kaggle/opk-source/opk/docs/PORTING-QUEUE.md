# Fleet porting queue

Snapshot of the "port everything to OPK" campaign. `opk/plugins/` is the
source of truth; several agents work in parallel, so this table drifts - check
the directory before starting a port.

Completeness gate (2026-12-13): **37/37 plugins complete** (`bun tools/opk-port-check/check.ts`). The tables below record the earlier campaign and its per-plugin verification notes; `opk/plugins/` is the current list.

Every port must pass:

```powershell
bun tools/opk-port-check/check.ts        # all plugins
bun tools/opk-port-check/check.ts <slug> # one plugin
```

It checks schema, source, VST3 entry, a wired Catch2 target, a README
Validation section, a spec, a provenance row, generated params and the codegen
registration - and rejects TODO markers.

## Ported

| Plugin | OPK slug | Verified here |
|---|---|---|
| Overlay Reverb | `overlay-reverb` | tests + pluginval 5/10 |
| Overlay Modulator | `overlay-modulator` | tests + pluginval 5 |
| Overlay Channel Strip | `overlay-channel-strip` | tests + pluginval 5 |
| Modi | `modi` | tests + pluginval 5 |
| Aero-Amp | `aero-amp` | tests + pluginval 5 |
| BeatHouse | `beat-house` | tests |
| MPC3000 (VST3) | `mpc-3000` | tests + pluginval 5 |
| Chop-Station | `chop-station` | tests (3 runs) |
| Nexus-Reverb | `nexus-reverb` | tests + pluginval 5 |
| Supa-Level | `supa-level` | tests + pluginval 5 |
| VocalPrep | `vocal-prep` | tests + pluginval 5 (pins libspecbleach, LGPL 2.1) |
| wavechip | `wavechip` | tests + pluginval 5 (1 upstream mayfail) |
| stringer | `stringer` | tests + pluginval 5 |
| 808-Designer | `808-designer` | tests + pluginval 5 |
|VE-1 Vinyl | `ve-1-vinyl` | tests |
| Ambios Pad | `ambios-pad` | parallel session |
| Resonance Piano | `resonance-piano` | parallel session |
| KR106 | `kr106` | parallel session |
| Beasty | `beasty` | parallel session |
| Temporal Delay | `temporal-delay` | parallel session |
| Overlay Lo-Fi | `overlay-lo-fi` | parallel session |
| Overlay Master | `overlay-master` | parallel session |
| Overlay Delay | `overlay-delay` | parallel session |
| Self-Synth | `self-synth` | parallel session |
| Tone Wheel | `tone-wheel` | tests + pluginval 5 (SDK example) |
| Effecto | `effecto` | tests + pluginval 5 |

## Queue

| Project | Notes |
|---|---|
| (none) | The fleet queue is empty - every scanned JUCE project has an OPK port. |

## Final batch (verified)

| Plugin | Tests |
|---|---|
| Perry Synth | 28 cases / 27,198 assertions |
| Overlay 80 (374 params, 18 pages) | 69 cases / 26,763 assertions |

## Rules of the road

- **Completeness gate:** every port must pass
  `bun tools/opk-port-check/check.ts <slug>`. It requires: params/surface
  schema, plugin source, VST3 entry, a Catch2 suite wired in CMake, a README
  with a Validation section (no TODO), a spec (no TODO), a PROVENANCE row
  (no TODO), generated params and a codegen registration. A port that fails
  the gate is not done.
- **`opk new` starts complete:** the scaffold now emits a test stub + test
  target, a spec stub and a TODO provenance row, so the gate fails from the
  first minute until the port is really finished.
- One port at a time per codegen pipeline: `opk new` and `codegen.ts` rewrite
  shared files (`codegen.json`, the UI registry), so parallel ports collide.
  For parallel ports: `codegen.ts` takes an internal lock and builds go
  through `tools/opk-lock/with-lock.ps1`.
- Every port is verified independently: build, Catch2, pluginval strictness 5
  (strictness 10 on the Release binary for release sign-off).
- DSP that is already JUCE-free is reused byte-identical (hash in
  `PROVENANCE.md`), never rewritten.
- A flaky test is a defect: root-cause it (see MPC3000 memory-pressure flake).
- A dropped agent is not finished work: re-dispatch the remainder to a fresh
  agent and let the gate confirm completeness.
