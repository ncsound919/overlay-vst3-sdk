# opk-new

Scaffolds a plugin from the OPK systems.

```powershell
# from opk/
bun tools/opk-new/new.ts "Tone Wheel" --type fx
bun tools/opk-new/new.ts "Glass Keys" --type synth
```

Options: `--type fx|synth`, `--force`, `--no-ui`.

What it creates in `plugins/<slug>/`:

| File | Purpose |
|---|---|
| `params.json` | parameters + meters (source of truth) |
| `surface.json` | declarative UI layout |
| `src/<Pascal>Plugin.h` | the OPK plugin (effect or one-voice synth) |
| `vst3/<Pascal>Vst3.cpp` | VST3 factory entry, permanent class ID from vendor + slug |
| `CMakeLists.txt` | one `opk_add_vst3_plugin()` call |
| `README.md` | build and edit notes |

It then appends the target to `codegen.json`, runs `opk-codegen` (C++ header,
TypeScript descriptors, surface, manifest, docs, shared UI registry) and
rebuilds the shared React bundle so the new surface is embedded.

Afterwards reconfigure so the plugin glob sees the new folder:

```powershell
cmake -S . -B build/msvc -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/msvc --target opk_<slug>
```

Generated files are committed like the rest of OPK's generated output;
`bun tools/opk-codegen/codegen.ts --check` keeps them honest.
