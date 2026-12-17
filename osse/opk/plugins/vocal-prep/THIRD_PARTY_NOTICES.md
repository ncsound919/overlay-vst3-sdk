# Third-Party Notices - Vocal Prep (OPK)

Scope: the VST3 / Standalone builds produced from this directory. This file
covers the code linked into those binaries. (The JUCE reference build in
`E:\VST PLUGINS\VocalPrep-vox` has its own notices.)

## First-party code

The following modules are original works authored for this product. They are
not third-party dependencies and carry no third-party license obligations:

| Module | Path | Notes |
|---|---|---|
| mic-preamp-modeler (mpm) | `src/dsp/mpm/` | authored for this product |
| SuperComp dynamics core | `src/dsp/supercomp/` | authored for this product |
| State-variable filter | `src/dsp/Svf.h` | authored for this product |
| Matched biquad | `src/dsp/MatchedBiquad.h` | authored for this product |

The OPK framework (`opk::Plugin`, VST3 adapter), the Vocal Prep DSP and the
Vocal Prep UI are likewise first-party code of this product. Terms for all
first-party code are set by the product's own license, not by this file.

## Third-party components

### Gearbase AnalogCore

- File: `src/dsp/gearbase/AnalogCore.hpp`
- License: **ISC** (per the Gearbase project)
- SHA-256: `BC738449B0F2FBA368E994B8308623B9EEB7721195CEC171BD46AB7A6FFA7BD5`

```
Copyright (c) 2024, Gearbase contributors

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```

### libspecbleach

- Source: https://github.com/lucianodato/libspecbleach (tag `v0.4.2`)
- In-tree copy: `src/specbleach/` (full source is shipped with the product)
- License: **LGPL-2.1-or-later**, (c) Luciano Dato - see `src/specbleach/LICENSE`
- Local change: `tonal_detector.c` uses a sliding-window median instead of
  re-sorting the window per bin (same median, fewer instructions). The change
  is in-tree under the same LGPL terms.

Distribution obligations (LGPL-2.1 section 6):

- **6b (shared library) is not practical for a VST3 on Windows.** The VST3 SDK
  loads modules with plain `LoadLibraryW` (`module_win32.cpp`), so a DLL placed
  next to the plugin is not reliably found by hosts, and 6b expects the library
  to already exist on the user's system.
- **6a**: distribute the library source (in-tree) plus the object code of the
  plugin and the link command, so a user can relink with a modified library.
  `tools/make-lgpl-kit.ps1` assembles exactly that kit (objects, exact link
  command, library source, notices) from a release build.
- **6c**: include a written offer, valid at least 3 years, to provide the 6a
  materials on request (`tools/WRITTEN-OFFER.md`).

Either way, ship the LGPL-2.1 text and this notice with the binary.

### PFFFT (bundled inside libspecbleach)

- Path: `src/specbleach/thirdparty/pffft/`
- License: UCAR/NCAR BSD-style, (c) 2004 University Corporation for
  Atmospheric Research, (c) 2013 Julien Pommier, (c) 2019 Hayati Ayguen,
  (c) 2020 Dario Mambro
- Full text: `src/specbleach/thirdparty/pffft/LICENSE.txt`

### VST3 SDK

- Source: Steinberg Media Technologies GmbH (`external/vst3sdk` in the OPK tree)
- License: **MIT**, (c) 2026 Steinberg Media Technologies GmbH - see
  `external/vst3sdk/LICENSE.txt`

## Notes

- No JUCE is linked into this build.
- CLAP and AAX adapters are not part of this plugin target and are not covered.
- If a distribution switches libspecbleach to a shared library
  (`BUILD_SHARED_LIBS=ON`), the LGPL relink obligation becomes a DLL ship with
  the LGPL text.
