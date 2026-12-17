# OPK benchmarks

Google Benchmark targets for the hot paths a host actually pays for: parameter
lookup, event ordering, state serialisation, the SPSC queues, the modulation
matrix and the audio process loop of the core example and a few real plugins.

The point is not a number, it is a **gate**: a DSP or core change that doubles a
process loop should fail a check, not ship.

## Build and run

```powershell
cmake --preset windows-release-bench
cmake --build --preset windows-release-bench
build/release-bench/benchmarks/opk_benchmarks.exe
```

The preset builds with MinGW g++ and turns the adapters off: benchmarks only
need `opk_core` and the plugin sources.

## The budget gate

```powershell
bun tools/opk-bench-gate/gate.ts `
  --exe build/release-bench/benchmarks/opk_benchmarks.exe `
  --exe build/release-bench/benchmarks/opk_bench_overlay_modulator.exe `
  --exe build/release-bench/benchmarks/opk_bench_overlay_master.exe
```

Two independent limits, both keyed by the exact benchmark name (including the
block-size suffix, e.g. `BM_PluginProcess_overlay_modulator/512`):

| File | Meaning |
|---|---|
| `budgets.json` | Absolute ceiling in nanoseconds per benchmark. A machine-class sanity bound: loose on purpose. |
| `baseline.json` | Committed reference time (best observed run). Fails above `baseline * tolerance` (default 2.0). This is the regression detector. |

A benchmark with neither entry is a warning, not a pass. A budget or baseline
entry that was not measured (filtered out or removed) is a warning too.
Warnings never fail the run; a breach does.

`opk verify` runs the same gate as its `bench` check when the executables exist
under `build/release-bench/benchmarks` (override with `--bench-dir`).

## Updating the baseline

After an intentional optimisation or a machine change:

```powershell
bun tools/opk-bench-gate/gate.ts --exe <...> --update-baseline
```

Commit `baseline.json` with the change that caused it, and say why in the
message. Never update the baseline to silence a regression you don't understand.

## Adding a benchmark

- Core path: add it to `opk_benchmarks.cpp`, give it a stable name, run the gate
  once to write the baseline, then add a budget to `budgets.json`.
- Plugin process loop: add the plugin to `OPK_PLUGIN_BENCHMARKS` in
  `CMakeLists.txt` (or configure with `-DOPK_PLUGIN_BENCHMARKS="a;b"`), passing
  its class, header and include directories. The shared
  `plugin_process_benchmark.cpp` registers `<name>/64` and `<name>/512`.

Benchmark names are a contract: budgets, baselines and reports key off them.
Rename one and update both JSON files in the same commit.
