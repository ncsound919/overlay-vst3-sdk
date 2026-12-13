# Overlay VST3 SDK

Source drop of the OPK plugin framework with the Overlay plugin family
(Reverb, Delay, Modulator, Master, Lo-Fi, Channel Strip), the Steinberg VST3
SDK, and the shared libraries needed to build VST3 plugins on Windows.

## Layout

```
.
├── osse/
│   └── opk/                     OPK plugin framework + Overlay plugins
│       ├── adapters/vst3/       VST3 adapter (the only Steinberg dependency)
│       ├── plugins/overlay-*/   Overlay plugin sources
│       └── external/vst3sdk/    Steinberg VST3 SDK
├── shared/
│   └── synth-foundation/        Shared DSP foundation library
└── third_party/
    └── webview2/                Microsoft.Web.WebView2 NuGet package (UI host)
```

The layout matches the paths `osse/opk/cmake/OpkWorkspace.cmake` expects, so
no path overrides are needed when the repository is cloned as the workspace
root.

## Prerequisites (Windows)

- CMake 3.24+
- MSVC (Visual Studio 2022 or Build Tools) - required for the VST3 adapter
- Ninja (or the Visual Studio generator)
- Git (CMake fetches Catch2 and nlohmann/json at configure time)
- Optional: Bun/Node for regenerating the React UI (`osse/opk/ui`) and
  parameter code; the prebuilt UI bundle (`dist/index.html`) and generated
  headers are committed.

## Build

Run from the repository root in a Developer PowerShell (MSVC environment):

```powershell
cmake -S osse/opk -B osse/opk/build -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DOPK_VST3_SDK_DIR="$PWD/osse/opk/external/vst3sdk" `
  -DOPK_WEBVIEW2_DIR="$PWD/third_party/webview2"

cmake --build osse/opk/build
```

Individual plugins can be built by target, e.g.:

```powershell
cmake --build osse/opk/build --target opk_overlay-reverb
```

Built VST3 bundles land under
`osse/opk/build/<config>/VST3/<Plugin Name>.vst3`.

Notes:

- `OPK_WEBVIEW2_DIR` must point at a WebView2 NuGet package; the copy under
  `third_party/webview2` is included so the UI host builds offline.
- The AAX SDK is not included. Set `OPK_AAX_SDK_DIR` and `OPK_BUILD_AAX=ON`
  if you want the Pro Tools adapter.
- `node_modules` directories are not included. Run `bun install` inside
  `osse/opk/ui/packages/opk-ui` (or a plugin's `ui` folder) only if you need
  to rebuild the UI.

## Overlay plugins

- `overlay-reverb` - convolution reverb
- `overlay-delay`
- `overlay-modulator`
- `overlay-master`
- `overlay-lo-fi`
- `overlay-channel-strip`

Each plugin has its own `README.md`, `CMakeLists.txt`, parameter/surface JSON
and generated headers.
