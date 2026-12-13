# Gearbase integration spec (v0.1)

OPK is an internal developer product that plugs into the existing
Gearbase/OSSE/VSTAudit loop. No new format is required in v0.1: an OPK build
is a VST3 bundle, which every tool in the workspace already understands.

## Where OPK fits

```
opk build -> MyPlugin.vst3
   |
   +-- Gearbase scan/compare/upgrade/validate/render  (library + memory)
   +-- OSSE manifest/render/analyze/design            (sound design)
   +-- VSTAudit audit + pluginval                     (quality gate)
   +-- Rack manifest/updater                         (distribution, later)
```

## Build output

- Standard VST3 bundle on Windows:
  `MyPlugin.vst3\Contents\x86_64-win\MyPlugin.vst3`.
- `moduleinfo.json` generated with name, version, vendor, class ID,
  category (`audio module class` / `instrument`).
- Embedded assets (later): React UI bundle in `Contents\Resources`.

Gearbase's scanner already reads `.vst3` bundles, `moduleinfo.json` and PE
version resources, so OPK plugins appear in the library with no scanner
change.

## Gearbase memory events

Recorded through Gearbase's `Memory` API (the same path the service's
`POST /api/vst/event` uses); `opk.build` and `opk.validate` are first-class
values in `EVENT_KINDS`:

| kind | payload | when |
|---|---|---|
| `opk.build` | plugin id, version, bundle sha256, config, duration | after a successful build |
| `opk.render` | manifest id, preset, render hash, peak/RMS | after a deterministic render |
| `opk.validate` | pluginval strictness, pass/fail, log path | after validation |
| `opk.design` | preset id, target, score | after OSSE design |

Rules:

- Every event carries a real artifact path and hash. A missing artifact is a
  failure, never an optimistic event.
- Hashes are SHA-256 of the plugin binary, matching Gearbase's existing
  bundle identity.

## Implemented (v0.1)

`gearbase/opk.ts`, exposed as `opk:build`, `opk:validate` and `opk:status`:

- `bun opk.ts build --config Debug` finds the newest built VST3, stages it to
  `Releases/<Name>/<config>/<Name>.vst3`, records it in the memory, merges it
  into `last-scan.json` (no full rescan), and writes an `opk.build` event.
- `bun opk.ts validate --strictness 10` runs pluginval on the staged bundle,
  keeps the full log, and writes an `opk.validate` event with the verdict.
- `bun opk.ts status` prints the remembered builds and the latest events.

Measured: `Releases/Hello Analog`, version 0.1.0,
sha256 `465e3171bc8a1153...`, `opk.validate` = pluginval 10 PASS.
`opk.render` and `opk.design` are reserved for the render/OSSE slices.

## OSSE

- OSSE's manifest export works unchanged because OPK plugins are VST3.
- Presets stay OSSE param-value JSON, re-applied through DawDreamer.
- OPK parameter IDs are stable strings, so an OSSE preset references
  `cutoff`, not an index.
- `opk render --preset` should eventually be a native OPK host path so OSSE no
  longer needs DawDreamer for OPK plugins; until then DawDreamer is the
  reference renderer and the two must agree on render hashes.

## VSTAudit

- Source audit: OPK core must pass the RT-safety and static rules (no
  allocation in `process`, no JUCE, fixed parameter IDs).
- Binary audit: pluginval strictness 5 and 10, no GUI skip once the WebView UI
  exists.
- The OPK adapter reports OPK-specific `agent_coding_tips` alongside standard
  findings in the repair queue.

## Rack / distribution

- `manifest.json` per release:
  `{ id, name, version, formats, platforms, sha256, url, minRackVersion }`.
- Rack reads the manifest for update checks and hash verification.
- Installer layouts: VST3 to `C:\Program Files\Common Files\VST3`, CLAP later
  to `...\CLAP`.
