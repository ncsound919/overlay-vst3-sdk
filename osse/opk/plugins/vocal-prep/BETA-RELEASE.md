# Vocal Prep (OPK) - beta notes

- **Version:** 1.0.0-beta (host state version 1.0.0)
- **Date:** 2026-12-16
- **Platform:** Windows x64, VST3
- **Framework:** Overlay VST3 SDK (OPK), no JUCE

This is the shipping OPK build. The JUCE reference lives in
`E:\VST PLUGINS\VocalPrep-vox` and is kept for DSP parity only.

## What is in the beta

| Area | State |
| --- | --- |
| Gain staging (trim, boost, auto stage) | done |
| Eight-band EQ with dynamics + hardware modes (Modern/Pultec/1073/SSL/API) | done |
| Spectral noise reduction (libspecbleach) | done |
| Mic modeling (measured profiles, directivity FIR, proximity, de-esser) | done |
| Preamp models (AnalogCore + 610 tone stack + 1073 EQ) | done |
| Resonance suppression (adaptive + static analyze/apply) | done |
| Dual SuperComp compressor | done |
| Vocal rider | done |
| Smart engine (latched decisions, ownership) | done |
| Web editor (WebView2 + React) | done |
| Factory programs | 23 |
| Host-visible program selector (`kIsProgramChange`) | done |

## Verification evidence (2026-12-16)

| Check | Result |
| --- | --- |
| Catch2 suite (Windows, MSVC) | 56 cases / 2162 assertions, pass |
| VST3 adapter suite | 16 cases / 383 assertions, pass |
| pluginval 2.0.0 L5 (GUI tests) + L10, `--rtcheck enabled` | SUCCESS (L10 + rtcheck re-run after parameter smoothing; L5 GUI from the round-3 run) |
| pluginval matrix 44.1/48/88.2/96/192 kHz, blocks 16-2048, repeat 2 | SUCCESS |
| VST3 validator (`bin/validator.exe`) | 47 tests passed, 0 failed |
| AddressSanitizer (Windows MSVC) | pass (56/2162) |
| Kaggle Linux: Catch2 suite | pass (56/2162) |
| Kaggle Linux: ASan + UBSan | pass |
| Kaggle Linux: RealtimeSanitizer (clang 20) | pass - no RT violations in `process()` |
| Kaggle Linux: ThreadSanitizer | SKIP - platform blocks its ASLR re-exec |
| Render driver (Linux, clang 18) | 9.9x realtime in latest run (machine variance ~20%) |
| Kaggle profile-driven optimizations | program instructions 1.747B -> 0.916B (-47.6%); render 3.79x -> 9.94x realtime (2000 blocks in 2.146 s) |

Headless tests: `build\verify-msvc\plugins\vocal-prep\opk_vocal_prep_tests.exe`.
Kaggle kernel: `djoochie/vocalprep-profile` (`kaggle/profile/`).

The pluginval multi-rate matrix row is from the optimization-round-3 build;
the smoothing change was re-run at 48 kHz (L10 + rtcheck).

## Known gaps before a public beta

1. **LGPL distribution materials.** libspecbleach is LGPL-2.1 and links
   statically. Every binary distribution must include the LGPL text and the
   section 6a materials (object-code kit + link command) or a written offer.
   `tools/make-lgpl-kit.ps1` assembles the kit; `tools/WRITTEN-OFFER.md` is the
   offer template. A shared-library variant is not practical for VST3 hosts
   (the SDK loads modules with plain `LoadLibraryW`).
2. **ThreadSanitizer** cannot run on Windows or on the Kaggle container
   (personality() blocked, `/proc/sys` read-only). The data-race review for the
   message/audio hand-off is by reading plus the single-threaded tests.
3. **CPU** has headroom for a later round: the remaining profile is led by
   the preamp halfband (13.5%), libm `exp2f/log2f/powf` calls (~14.8%), tonal
   detection (8.2%) and masking spread/veto (8.4%). Each further change needs
   a Kaggle profile round.
4. **Code signing** is not done; pluginval's Authenticode check is a
   documented waiver.
5. **Human beta test** in a real DAW has not been done yet.

## Beta test checklist

Automated evidence covers the mechanics (`[auto]`); these still need a human
ear in a DAW:

- [ ] Insert the VST3 on a sung phrase; audio passes and the editor opens.
      `[auto]` pluginval editor + audio processing tests.
- [ ] Cycle all 23 programs; no clicks, no stale parameters.
      `[auto]` preset uniqueness/range/re-application tests.
- [ ] Move every Smart-owned control after enabling Smart; confirm it releases.
      `[auto]` Smart ownership-release tests.
- [ ] Toggle resonance on/off and switch preamp models; latency does not change.
      `[auto]` fixed-latency tests.
- [ ] Save and reload the session; parameters and program restore.
      `[auto]` pluginval state restoration + held-band round-trip.
- [ ] Listen for denoiser artefacts on breath and sibilance at Amount 50-100.

## Build

```powershell
# from the opk root, in a vcvars64 shell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release --target opk_vocal-prep opk_vocal_prep_tests
build\msvc-release\plugins\vocal-prep\opk_vocal_prep_tests.exe
```

The VST3 bundle lands in `build/msvc-release/VST3/Release/Vocal Prep.vst3`.
