# AAX adapter

Pro Tools support for OPK. Hello Analog builds as an AAX Native plug-in and the
audio bridge is covered by host-free unit tests (also clean under ASan and
clang-tidy). It has not been loaded in Pro Tools yet (that needs an iLok and a
Pro Tools Developer build), and the AAX Validator is not installed here -
DigiShell is only distributed through the Avid developer downloads.

## SDK

The AAX SDK is Avid's, dual-licensed under the Avid AAX SDK agreement or
GPLv3. It is not part of the OPK source: this workspace keeps a copy in
`opk/external/aaxsdk` (git-ignored in a versioned checkout), obtained from:

- <https://developer.avid.com/aax> (Avid account, click-through agreement), or
- <https://github.com/audiosdk/aax> (public mirror)

Point CMake at it when it lives elsewhere:

```powershell
cmake --preset windows-msvc-debug `
  -DOPK_BUILD_AAX=ON `
  -DOPK_AAX_SDK_DIR="E:/SDKs/avid/aax-sdk/current"
```

`OPK_AAX_SDK_DIR` must contain `Interfaces/AAX.h` and
`Libs/AAXLibrary/source/`.

## Implementation

| Piece | File | Role |
|---|---|---|
| Data model | `OpkAaxProcessor.h/.cpp` | Owns the `opk::Plugin`; registers AAX parameters, bypass and packets; implements state chunks |
| Audio bridge | `OpkAaxProcessor.cpp` | `ProcessFunction`/`RenderBlock`: copies host input to output, applies queued parameter changes, calls `Plugin::process` |
| Entry point | `HelloAnalogAax.cpp` | Effect descriptor, algorithm component, `GetEffectDescriptions` |
| Tests | `OpkAaxProcessorTests.cpp` | Catch2: buffer bridging, bypass copy-through, parameter dispatch - no Pro Tools needed |

Built targets:

- `opk_aax_sdk` - AAXLibrary compiled from the SDK sources.
- `opk_aax_adapter` - the OPK data model and audio bridge.
- `opk_hello_analog_aax` - the plug-in, written to
  `build/<preset>/aax/Hello Analog.aaxplugin/Contents/X64/`.
- `opk_aax_tests` - host-free bridge tests.

AAX identity is defined in `OpkAaxProcessor.h` (`kManufacturerID`,
`kProductID`, `kNativePlugInID`, `kOpkChunkID`).

## Validation and release

| Step | Requirement |
|---|---|
| Load in Pro Tools | iLok authorization; unsigned builds only in **Pro Tools Developer** |
| Validate | AAX Validator / DigiShell from the SDK downloads (set `OPK_AAX_VALIDATOR_EXECUTABLE` and `OPK_AAX_BUNDLE` to get the `opk_aax_validate` target) |
| Ship | PACE Eden signing tools + a **physical iLok** (manual step, cannot be CI-automated) |
| Platforms | Windows and macOS only (MSVC / Xcode; no MinGW, no Linux) |

AAX cannot be rendered or measured by OSSE's DawDreamer harness - DawDreamer
hosts VST3/AU/LV2 only. AAX is a build/validate/sign format in this toolkit;
sound design and analysis stay on the VST3 side.

## Licensing decision before shipping

Using the SDK under GPLv3 affects how the resulting plugin can be licensed.
The Avid agreement route avoids that. Decide before distributing an AAX build.
