# opk-port-check

Completeness gate for ported plugins. Run after every port; a port that
fails it is not done.

```powershell
bun tools/opk-port-check/check.ts              # all plugins
bun tools/opk-port-check/check.ts modi         # one plugin
bun tools/opk-port-check/check.ts --pluginval  # also launch each VST3 in pluginval 5 (slow)
bun tools/opk-port-check/check.ts --json
```

## What it checks per plugin

- `params.json` and `surface.json` exist and parse.
- `src/*Plugin.h` and a `vst3/` entry point exist.
- `src/*Tests.cpp` exists and a test target is wired in `CMakeLists.txt`.
- `README.md` is a real port README (not the scaffold), has a Validation
  section and no `TODO` markers.
- `specs/<slug>.md` exists with no `TODO` markers.
- `PROVENANCE.md` has a row for `plugins/<slug>` with no `TODO` markers.
- `generated/opk_params.generated.h` exists and `codegen.json` registers the
  plugin.

With `--pluginval` the built bundle at `build/msvc-debug/VST3/Debug/<name>.vst3`
must also pass pluginval strictness 5. The bundle name comes from the
generated manifest.
