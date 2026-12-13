# Kaggle reverb sanitizers - results

Kernel `terrenceperry/opk-reverb-sanitizers-kernel` (private), Linux x86-64.
Stress: 300 blocks of stereo processing while three automation threads call
`paramChanged` on every parameter and a fourth thread loops
`saveState`/`loadState`.

## TSan

```
--- tsan: RUN ---
finite=1
--- tsan: exit 0 ---
TSAN: CLEAN
```

First run (before the fix) reported:

```
SUMMARY: ThreadSanitizer: data race synth_foundation/SmoothedValue.h:23
  in synth_foundation::SmoothedValue::setImmediate(float)
```

`OverlayReverbPlugin::loadState` wrote the smoothers directly from the state
thread while `process()` read them on the audio thread. Fixed by removing the
cross-thread `setImmediate`: the target atomic is stored and the audio thread's
`updateControl()` applies it. Re-run: clean.

## RTSan

```
RTSAN: NOT RUN (no clang++)
```

The Kaggle image has g++ only, and internet is disabled so Clang cannot be
installed. RTSan needs Clang 20+ on a Linux or macOS target; OPK's
`unix-clang-rtsan` preset covers it on such a machine. This is an honest
NOT RUN, not a pass.

## What this proves

- The Overlay Reverb's concurrent automation/state/process path is data-race
  free under TSan (after one real fix).
- RTSan evidence is still missing because the toolchain is unavailable in
  every environment reachable from here (Windows targets are unsupported by
  RTSan; Kaggle has no Clang).
