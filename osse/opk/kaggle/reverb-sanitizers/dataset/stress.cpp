// Concurrency stress for Overlay Reverb, meant to run under TSan and RTSan.
//
//   automation threads -> paramChanged (shape params trigger IR rebuilds)
//   state thread        -> saveState / loadState
//   main thread         -> process (the realtime path)
//
// Prints "finite=1" and exits 0 when the rendered audio stayed finite.

#include <atomic>
#include <cmath>
#include <cstdio>
#include <span>
#include <thread>
#include <vector>

#include "OverlayReverbPlugin.h"

int main()
{
    using opk::plugins::OverlayReverbPlugin;

    OverlayReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{ 48000.0, 256 });

    std::atomic<bool> stop{ false };
    std::vector<std::thread> workers;

    for (int worker = 0; worker < 3; ++worker) {
        workers.emplace_back([&plugin, &stop, worker] {
            int i = worker;
            while (!stop.load(std::memory_order_relaxed)) {
                const int index = (i++) % OverlayReverbPlugin::kNumParams;
                const auto& info = plugin.params().info(index);
                const float t = static_cast<float>(i % 17) / 16.0f;
                plugin.paramChanged(index, info.min + (info.max - info.min) * t);
            }
        });
    }

    workers.emplace_back([&plugin, &stop] {
        std::vector<std::byte> buffer(1 << 16);
        while (!stop.load(std::memory_order_relaxed)) {
            opk::StateWriter writer(buffer);
            plugin.saveState(writer);
            if (!writer.finalize()) continue;
            opk::StateReader reader{ std::span<const std::byte>(buffer.data(), writer.bytesWritten()) };
            if (reader.ok()) plugin.loadState(reader);
        }
    });

    std::vector<float> left(256);
    std::vector<float> right(256);
    float* channels[2] = { left.data(), right.data() };

    opk::ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = 256;

    bool finite = true;
    for (int block = 0; block < 300; ++block) {
        for (int i = 0; i < 256; ++i) {
            const float t = static_cast<float>(block * 256 + i);
            left[static_cast<std::size_t>(i)] = 0.1f * std::sin(0.05f * t);
            right[static_cast<std::size_t>(i)] = 0.05f * std::sin(0.03f * t);
        }
        plugin.process(context, opk::AudioBlock{ channels, 2, 256 }, {});
        for (int i = 0; i < 256; ++i) {
            finite = finite && std::isfinite(left[static_cast<std::size_t>(i)])
                     && std::isfinite(right[static_cast<std::size_t>(i)]);
        }
    }

    stop.store(true, std::memory_order_relaxed);
    for (auto& worker : workers) worker.join();

    std::printf("finite=%d\n", finite ? 1 : 0);
    return finite ? 0 : 1;
}
