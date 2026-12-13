// Micro-benchmarks for the hot paths that matter to hosts and the OSSE render
// harness: parameter lookup, state serialisation and the audio process loop.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <benchmark/benchmark.h>

#include "HelloAnalog.h"
#include "opk/params.h"
#include "opk/state.h"

namespace {

void fillRegistry(opk::ParamRegistry& registry, std::array<std::string, opk::kMaxParams>& names) {
    for (int i = 0; i < opk::kMaxParams; ++i) {
        names[static_cast<std::size_t>(i)] = "param_" + std::to_string(i);
        opk::ParamInfo info;
        info.id = names[static_cast<std::size_t>(i)];
        info.name = info.id;
        info.min = 0.0f;
        info.max = 1.0f;
        info.defaultValue = 0.5f;
        registry.add(info);
    }
}

std::size_t makeStateChunk(std::array<std::byte, 512>& buffer) {
    opk::examples::HelloAnalog plugin;
    opk::StateWriter writer(buffer);
    plugin.saveState(writer);
    writer.finalize();
    return writer.bytesWritten();
}

} // namespace

static void BM_StableParamId(benchmark::State& state) {
    for (auto _ : state) {
        (void)_;
        benchmark::DoNotOptimize(opk::stableParamId("cutoff"));
    }
}
BENCHMARK(BM_StableParamId);

static void BM_RegistryFind512(benchmark::State& state) {
    opk::ParamRegistry registry;
    std::array<std::string, opk::kMaxParams> names;
    fillRegistry(registry, names);
    const std::string& target = names[opk::kMaxParams - 1];

    for (auto _ : state) {
        (void)_;
        benchmark::DoNotOptimize(registry.find(target));
    }
}
BENCHMARK(BM_RegistryFind512);

static void BM_RegistryAdd(benchmark::State& state) {
    for (auto _ : state) {
        (void)_;
        opk::ParamRegistry registry;
        std::array<std::string, opk::kMaxParams> names;
        fillRegistry(registry, names);
        benchmark::DoNotOptimize(registry.size());
    }
}
BENCHMARK(BM_RegistryAdd);

static void BM_StateRead(benchmark::State& state) {
    std::array<std::byte, 512> buffer{};
    const std::size_t size = makeStateChunk(buffer);

    for (auto _ : state) {
        (void)_;
        opk::StateReader reader(std::span<const std::byte>(buffer.data(), size));
        std::uint32_t count = 0;
        reader.readU32(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint64_t id = 0;
            float value = 0.0f;
            reader.readU64(id);
            reader.readF32(value);
            benchmark::DoNotOptimize(id);
            benchmark::DoNotOptimize(value);
        }
    }
}
BENCHMARK(BM_StateRead);

static void BM_Crc32_4k(benchmark::State& state) {
    std::array<std::uint8_t, 4096> data{};
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<std::uint8_t>(i * 31u);
    }

    for (auto _ : state) {
        (void)_;
        benchmark::DoNotOptimize(opk::crc32(data.data(), data.size()));
    }
}
BENCHMARK(BM_Crc32_4k);

static void BM_HelloAnalogProcess512(benchmark::State& state) {
    opk::examples::HelloAnalog plugin;
    plugin.prepare(opk::PrepareContext{48000.0, 512});

    std::vector<float> left(512, 0.1f);
    std::vector<float> right(512, 0.1f);
    float* channels[2] = {left.data(), right.data()};

    opk::ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = 512;

    for (auto _ : state) {
        (void)_;
        plugin.process(context, opk::AudioBlock{channels, 2, 512}, {});
        benchmark::DoNotOptimize(left[0]);
    }
}
BENCHMARK(BM_HelloAnalogProcess512);

BENCHMARK_MAIN();
