# Kaggle convolution bench - results

Run on Kaggle's Linux CPU (kernel `terrenceperry/opk-convolution-bench-kernel`,
private). 30 s of white-noise audio through a 1.2 s synthetic IR at 48 kHz,
256-sample blocks, OPK zero-latency partitioned convolution.

| Build | Render time | Realtime factor | Peak | Checksum |
|---|---|---|---|---|
| Release, runtime dispatch (SSE2 on x86-64) | 2.460 s | **12.2x** | 618.61 | 1647513211.371 |
| Release, AVX2 + FMA | 2.389 s | **12.6x** | 618.61 | 1647513211.101 |
| ASan + UBSan | 10.253 s | 2.9x | 618.61 | 1647513211.371 |

## What this proves

- **Sanitizer evidence**: ASan + UBSan run the full convolution render with no
  memory or undefined-behaviour reports (`ALL OK`). This closes the audit gap
  "no sanitizer run" for the DSP path.
- **Throughput**: ~12x realtime for a long 1.2 s IR on a current Kaggle CPU.
  This laptop (i5-7200U, 15 W) is the reason local validator runs are slow.
- **AVX2 vs SSE2**: only ~3% faster, which confirms the tail is now largely
  memory-bound rather than compute-bound. More SIMD width is not the lever.
- The checksum difference between the SSE2 and FMA builds (last digits) is the
  expected float contraction difference, not a behavioural change; the peak is
  identical and the plugin's 1104-assertion suite (including exact
  convolution tests) gates correctness.

The large peak value comes from the benchmark's deliberately energetic
synthetic IR (peak-normalised decaying noise), not from a gain bug.

## Reproduce

See [README.md](README.md). Both the dataset and the kernel are private.
