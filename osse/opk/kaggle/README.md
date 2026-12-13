# Kaggle compute for OPK

Remote Linux compute for the parts of OPK's verification matrix that Windows
cannot run or that benefit from a clean, disposable machine: ASan/UBSan runs
and libFuzzer.

## What runs where

| Job | Where | Why |
|---|---|---|
| VST3 builds, pluginval, WebView2 UI | Local Windows (MSVC) | Kaggle is Linux: no WebView2, no VST3 host |
| ASan / UBSan core + tests | Kaggle (or local clang preset) | Clean Linux toolchain, disposable |
| libFuzzer state target | Kaggle | Needs Clang + `-fsanitize=fuzzer` |

## Layout

```
kaggle/
  opk-source/          source snapshot staged for the dataset (generated)
    dataset-metadata.json
  opk-sanitizers/      the kernel
    kernel-metadata.json
    opk-sanitizers.py
```

The dataset contains a filtered copy of the OPK source (no build dirs, no
VST3 SDK, no UI bundle) plus `synth-foundation`.

## Push and pull

> A kernel started while a dataset version is still processing can mount an
> empty input tree. If the log says the source was not found, wait for the
> dataset page to finish and push the kernel again.

```powershell
# 1. Stage the source snapshot (from the opk root)
powershell -File kaggle/stage-source.ps1

# 2. Create or version the dataset
kaggle datasets create -p kaggle/opk-source --dir-mode zip
kaggle datasets version -p kaggle/opk-source --dir-mode zip -m "source update"

# 3. Push the kernel (runs immediately)
kaggle kernels push -p kaggle/opk-sanitizers

# 4. Status and output
kaggle kernels status terrenceperry/opk-sanitizers
kaggle kernels output terrenceperry/opk-sanitizers -p kaggle/output
```

## Last verified run

Kernel `terrenceperry/opk-sanitizers`, 2026-12-12, Ubuntu Clang 18.1.3:

| Job | Verdict |
|---|---|
| ASan + ctest | **PASS** (17/17 tests) |
| UBSan + ctest | **PASS** (17/17 tests) |
| libFuzzer `opk_state_fuzzer` | **PASS** - 4,253,177 runs in 181 s, 61 edges, 75 features, 39 new corpus units, no crashes |

The same run surfaced and fixed a real bug: the fuzz target was missing the
`examples/hello_analog/generated` include directory. Pulled artifacts live in
`kaggle/output/` (`out/summary.md` plus the kernel log).

## What the kernel does

`opk-sanitizers.py` extracts the dataset, installs Clang/Ninja if missing, then:

1. `OPK_ENABLE_ASAN=ON` - build + `ctest`.
2. `OPK_ENABLE_UBSAN=ON` - build + `ctest`.
3. `OPK_BUILD_FUZZERS=ON` - build `opk_state_fuzzer`, run it for 180 s against
   `fuzz/corpus/state` with `fuzzer,address,undefined`.

Verdicts land in `/kaggle/working/out/summary.md`, pulled into `kaggle/output/`.

The VST3 adapter and the plugin VST3 targets are disabled in these builds
(`OPK_BUILD_VST3=OFF`), so this job covers `opk_core`, the examples and the
fuzz target; plugin-level VST3 validation stays local.
