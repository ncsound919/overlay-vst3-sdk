# opk-codegen

One parameter schema -> C++ registry, TypeScript descriptors, Markdown docs.

```powershell
# from opk/
bun tools/opk-codegen/codegen.ts          # regenerate
bun tools/opk-codegen/codegen.ts --check  # CI: fail if generated files are stale
```

Targets live in [`codegen.json`](../../codegen.json). Each target maps one
`params.json` to any of:

| Output | Used by |
|---|---|
| `header` | `opk::generated::register<Plugin>Params`, `kPluginName/Vendor/Version/UniqueId`, `k<Plugin>Vst3Ids` |
| `typescript` | `@opk/ui` mock bridge, control/group metadata, typed parameter IDs |
| `surface` + `surfaceTypescript` | Declarative UI layout, validated against the parameter/meter IDs, rendered by `Surface.tsx` |
| `manifest` | Gearbase/Rack identity: parameters with VST3 IDs, meters, and canonical SHA-256 hashes of parameters, meters, surface and the plugin |
| `markdown` | Parameter reference docs |

## Schema

```json
{
  "plugin": { "id": "hello-analog", "name": "Hello Analog", "vendor": "Overlay", "version": "0.1.0", "uniqueId": 1330666312 },
  "params": [
    { "id": "cutoff", "name": "Cutoff", "unit": "Hz", "kind": "continuous",
      "min": 20, "max": 20000, "default": 1800, "skew": 0.35, "smoothMs": 15,
      "ui": { "control": "knob", "group": "Filter" } }
  ]
}
```

## Surface

`surface.json` describes the UI declaratively:

```json
{
  "version": "opk.ui/1",
  "theme": "rack",
  "pages": [
    { "id": "main", "title": "Main",
      "groups": [
        { "title": "Filter",
          "widgets": [
            { "kind": "knob", "param": "cutoff" },
            { "kind": "meter", "meter": "out.l" }
          ] } ] } ]
}
```

Widget kinds: `knob`, `fader`, `toggle`, `segmented`, `meter`, `readout`,
`xy`, `keys`. Every `param` and `meter` must exist in `params.json`;
`segmented` needs at least two `options`. Page IDs are unique.

Canonical JSON (sorted keys) is hashed with SHA-256, so the surface identity is
independent of file formatting and is recorded in the generated manifest.

## Rules

- `id` matches `^[a-z][a-z0-9_.-]*$`, is unique and is permanent: it is the
  preset key, the source of the 64-bit stable ID and the VST3 ID.
- `min < max`, `default` inside the range, `skew > 0`, `smoothMs >= 0`.
- VST3 IDs are 31-bit FNV-1a hashes with bit 31 cleared and 0 reserved.
  A collision fails generation.
- Generated files are committed so the SDK builds without Bun. `--check`
  keeps them honest.
