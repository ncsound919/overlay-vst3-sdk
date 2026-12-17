// One plugin's process loop under Google Benchmark. The plugin is selected at
// compile time so every plugin shares this file:
//
//   OPK_BENCH_PLUGIN_HEADER  header to include, e.g. OverlayModulatorPlugin.h
//   OPK_BENCH_PLUGIN_CLASS   fully qualified class, e.g. opk::plugins::OverlayModulatorPlugin
//   OPK_BENCH_PLUGIN_NAME    benchmark base name, e.g. BM_PluginProcess_overlay_modulator
//
// Registered results are <name>/64 and <name>/512 (block size in frames), so a
// budget in benchmarks/budgets.json covers each block size separately.

#include <cstddef>
#include <vector>

#include <benchmark/benchmark.h>

#include <opk/plugin.h>

#include OPK_BENCH_PLUGIN_HEADER

static void BM_PluginProcess(benchmark::State& state) {
    const int blockSize = static_cast<int>(state.range(0));
    OPK_BENCH_PLUGIN_CLASS plugin;
    plugin.prepare(opk::PrepareContext{48000.0, blockSize});

    std::vector<float> left(static_cast<std::size_t>(blockSize), 0.1f);
    std::vector<float> right(static_cast<std::size_t>(blockSize), 0.1f);
    float* channels[2] = {left.data(), right.data()};

    opk::ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = blockSize;

    for (auto _ : state) {
        (void)_;
        plugin.process(context, opk::AudioBlock{channels, 2, blockSize}, {});
        benchmark::DoNotOptimize(left[0]);
    }
    state.SetItemsProcessed(state.iterations() * blockSize);
}
BENCHMARK(BM_PluginProcess)->Arg(64)->Arg(512)->Name(OPK_BENCH_PLUGIN_NAME);

BENCHMARK_MAIN();
