// Micro-benchmarks for the hot paths that matter to hosts and the OSSE render
// harness: parameter lookup, event ordering, state serialisation, the lock-free
// queues, the modulation matrix and the audio process loop.
//
// Benchmark names are a contract: benchmarks/budgets.json, benchmarks/baseline.json
// and tools/opk-bench-gate/gate.ts key off them. Rename one and update both files.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <benchmark/benchmark.h>

#include "HelloAnalog.h"
#include "opk/events.h"
#include "opk/modulation.h"
#include "opk/params.h"
#include "opk/spsc_queue.h"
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

// ---------------------------------------------------------------- parameters --

static void BM_StableParamId(benchmark::State& state) {
    // Hide the string from the optimiser: with a literal argument the
    // constexpr hash is folded at compile time and the loop measures nothing.
    std::string id = "cutoff";
    benchmark::DoNotOptimize(id);
    for (auto _ : state) {
        (void)_;
        benchmark::DoNotOptimize(opk::stableParamId(id));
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

static void BM_RegistryFindMiss(benchmark::State& state) {
    opk::ParamRegistry registry;
    std::array<std::string, opk::kMaxParams> names;
    fillRegistry(registry, names);
    const std::string target = "not_a_param";

    for (auto _ : state) {
        (void)_;
        benchmark::DoNotOptimize(registry.find(target));
    }
}
BENCHMARK(BM_RegistryFindMiss);

static void BM_RegistryAdd(benchmark::State& state) {
    // Names and metadata are prepared once: the loop measures add(), not 512
    // string allocations and teardown.
    std::array<std::string, opk::kMaxParams> names;
    std::array<opk::ParamInfo, opk::kMaxParams> infos{};
    for (int i = 0; i < opk::kMaxParams; ++i) {
        names[static_cast<std::size_t>(i)] = "param_" + std::to_string(i);
        opk::ParamInfo& info = infos[static_cast<std::size_t>(i)];
        info.id = names[static_cast<std::size_t>(i)];
        info.name = info.id;
        info.min = 0.0f;
        info.max = 1.0f;
        info.defaultValue = 0.5f;
    }

    for (auto _ : state) {
        (void)_;
        opk::ParamRegistry registry;
        for (const opk::ParamInfo& info : infos) registry.add(info);
        benchmark::DoNotOptimize(registry.size());
    }
}
BENCHMARK(BM_RegistryAdd);

static void BM_RegistryNormalise(benchmark::State& state) {
    opk::ParamRegistry registry;
    std::array<std::string, opk::kMaxParams> names;
    fillRegistry(registry, names);
    const opk::ParamIndex index = opk::kMaxParams - 1;

    for (auto _ : state) {
        (void)_;
        benchmark::DoNotOptimize(registry.normalise(index, 0.37f));
    }
}
BENCHMARK(BM_RegistryNormalise);

static void BM_ParamFormatValue(benchmark::State& state) {
    opk::ParamInfo info;
    info.id = "cutoff";
    info.name = "Cutoff";
    info.unit = "Hz";
    info.min = 20.0f;
    info.max = 20000.0f;
    char buffer[64];

    for (auto _ : state) {
        (void)_;
        benchmark::DoNotOptimize(info.formatValue(440.0f, buffer, sizeof buffer));
    }
}
BENCHMARK(BM_ParamFormatValue);

// -------------------------------------------------------------------- events --

static void BM_EventListSort1024(benchmark::State& state) {
    // Reverse sample offsets are insertion sort's worst case.
    opk::EventList source;
    for (int i = 0; i < opk::EventList::kMaxEvents; ++i) {
        opk::Event event;
        event.type = opk::EventType::ParamValue;
        event.sampleOffset = opk::EventList::kMaxEvents - i;
        event.param = i % opk::kMaxParams;
        event.value = 0.5f;
        source.add(event);
    }

    for (auto _ : state) {
        (void)_;
        opk::EventList events = source; // same copy cost every iteration
        events.sortBySampleOffset();
        int offset = events.view().front().sampleOffset;
        benchmark::DoNotOptimize(offset);
    }
}
BENCHMARK(BM_EventListSort1024);

// --------------------------------------------------------------------- state --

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

static void BM_StateWrite(benchmark::State& state) {
    opk::examples::HelloAnalog plugin;
    std::array<std::byte, 512> buffer{};

    for (auto _ : state) {
        (void)_;
        opk::StateWriter writer(buffer);
        plugin.saveState(writer);
        writer.finalize();
        benchmark::DoNotOptimize(writer.bytesWritten());
    }
}
BENCHMARK(BM_StateWrite);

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

// ---------------------------------------------------------------- thread queue --

static void BM_SpscQueueRoundTrip(benchmark::State& state) {
    opk::SpscQueue<opk::Event, 1024> queue;
    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.param = 7;
    event.value = 0.5f;
    opk::Event out;

    for (auto _ : state) {
        (void)_;
        for (int i = 0; i < 512; ++i) queue.push(event);
        for (int i = 0; i < 512; ++i) queue.pop(out);
        benchmark::DoNotOptimize(out);
    }
}
BENCHMARK(BM_SpscQueueRoundTrip);

// ---------------------------------------------------------------- modulation --

static void BM_ModMatrixTickProcess(benchmark::State& state) {
    opk::ModMatrix matrix;
    std::array<int, opk::ModMatrix::kMaxSources> sources{};
    for (int i = 0; i < opk::ModMatrix::kMaxSources; ++i) {
        const bool lfo = (i % 4) == 0;
        sources[static_cast<std::size_t>(i)] =
            matrix.addSource({"src", "Src", lfo ? opk::ModSourceKind::Lfo : opk::ModSourceKind::Macro,
                              lfo});
    }
    for (int route = 0; route < opk::ModMatrix::kMaxRoutes; ++route) {
        matrix.addRoute({sources[static_cast<std::size_t>(route % opk::ModMatrix::kMaxSources)],
                         route % 128, 0.1f});
    }

    std::array<float, 512> offsets{};
    for (auto _ : state) {
        (void)_;
        offsets.fill(0.0f);
        matrix.tick(512, 48000.0);
        matrix.process(offsets.data(), static_cast<int>(offsets.size()));
        benchmark::DoNotOptimize(offsets[0]);
    }
}
BENCHMARK(BM_ModMatrixTickProcess);

// ----------------------------------------------------------------- processing --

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

static void BM_HelloAnalogProcess512Events(benchmark::State& state) {
    opk::examples::HelloAnalog plugin;
    plugin.prepare(opk::PrepareContext{48000.0, 512});

    std::vector<float> left(512, 0.1f);
    std::vector<float> right(512, 0.1f);
    float* channels[2] = {left.data(), right.data()};

    opk::ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = 512;

    std::array<opk::Event, 16> events{};
    for (std::size_t i = 0; i < events.size(); ++i) {
        events[i].type = opk::EventType::ParamValue;
        events[i].sampleOffset = static_cast<std::int32_t>(i * 32);
        events[i].param = static_cast<std::int32_t>(i % 4);
        events[i].value = 0.5f;
    }

    for (auto _ : state) {
        (void)_;
        plugin.process(context, opk::AudioBlock{channels, 2, 512}, events);
        benchmark::DoNotOptimize(left[0]);
    }
}
BENCHMARK(BM_HelloAnalogProcess512Events);

BENCHMARK_MAIN();
