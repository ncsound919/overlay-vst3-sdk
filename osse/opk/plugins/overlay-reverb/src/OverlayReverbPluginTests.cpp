// Host-free tests for the Overlay Reverb OPK port: convolution exactness and
// zero-latency alignment, plugin render sanity, parameter dispatch and state
// round-trip (including the IR path).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <thread>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "OverlayReverbPlugin.h"
#include "dsp/Convolution.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr float kPi = 3.14159265358979323846f;

// A tiny PCM16 mono WAV so the file loader and the state path are exercised.
std::filesystem::path writeTestWav() {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "opk_overlay_reverb_test.wav";
    constexpr int frames = 64;
    std::vector<std::int16_t> samples(frames);
    for (int i = 0; i < frames; ++i) {
        samples[static_cast<std::size_t>(i)] =
            static_cast<std::int16_t>(16000.0 * std::exp(-static_cast<double>(i) / 12.0));
    }

    const std::uint32_t dataBytes = static_cast<std::uint32_t>(frames * 2);
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&out](std::uint32_t value) {
        const char bytes[4] = {static_cast<char>(value & 0xFF),
                               static_cast<char>((value >> 8) & 0xFF),
                               static_cast<char>((value >> 16) & 0xFF),
                               static_cast<char>((value >> 24) & 0xFF)};
        out.write(bytes, 4);
    };
    auto u16 = [&out](std::uint16_t value) {
        const char bytes[2] = {static_cast<char>(value & 0xFF),
                               static_cast<char>((value >> 8) & 0xFF)};
        out.write(bytes, 2);
    };
    out.write("RIFF", 4);
    u32(36 + dataBytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    u32(16);
    u16(1);                 // PCM
    u16(1);                 // mono
    u32(48000);             // sample rate
    u32(48000 * 2);         // byte rate
    u16(2);                 // block align
    u16(16);                // bits
    out.write("data", 4);
    u32(dataBytes);
    out.write(reinterpret_cast<const char*>(samples.data()), dataBytes);
    return path;
}

struct Render {
    std::uint64_t hash = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
};

void hashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
}

Render render(opk::plugins::OverlayReverbPlugin& plugin, int blocks = 8) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    Render result;

    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            const float t = static_cast<float>((block * kBlockSize + i) / kSampleRate);
            left[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * kPi * 220.0f * t);
            right[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * kPi * 330.0f * t);
        }

        float* channels[2] = {left.data(), right.data()};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});

        for (int i = 0; i < kBlockSize; ++i) {
            for (const float sample :
                 {left[static_cast<std::size_t>(i)], right[static_cast<std::size_t>(i)]}) {
                result.finite = result.finite && std::isfinite(sample);
                result.peak = std::max(result.peak, std::fabs(sample));
                hashFloat(result.hash, sample);
            }
        }
    }
    return result;
}

} // namespace

TEST_CASE("convolution reproduces a short IR exactly", "[convolution]") {
    overlay::reverb::dsp::Convolution convolution;
    convolution.prepare(256);

    const std::array<float, 3> ir{1.0f, 0.5f, 0.25f};
    convolution.loadIr(ir.data(), ir.data(), static_cast<int>(ir.size()), false, false);

    std::array<float, 32> left{};
    std::array<float, 32> right{};
    left[0] = 1.0f;
    right[0] = 1.0f;
    convolution.process(left.data(), right.data(), static_cast<int>(left.size()));

    CHECK(left[0] == Catch::Approx(1.0f).margin(1.0e-5f));
    CHECK(left[1] == Catch::Approx(0.5f).margin(1.0e-5f));
    CHECK(left[2] == Catch::Approx(0.25f).margin(1.0e-5f));
    for (int i = 3; i < 32; ++i) CHECK(std::abs(left[static_cast<std::size_t>(i)]) < 1.0e-5f);
}

TEST_CASE("convolution tail is sample aligned (zero latency)", "[convolution]") {
    overlay::reverb::dsp::Convolution convolution;
    convolution.prepare(256);

    // A tap far beyond the first partition must appear at its exact sample.
    std::vector<float> ir(1000, 0.0f);
    ir[0] = 0.5f;
    ir[700] = 1.0f;
    convolution.loadIr(ir.data(), ir.data(), static_cast<int>(ir.size()), false, false);

    std::vector<float> left(1024, 0.0f);
    std::vector<float> right(1024, 0.0f);
    left[0] = 1.0f;
    right[0] = 1.0f;
    convolution.process(left.data(), right.data(), static_cast<int>(left.size()));

    CHECK(left[0] == Catch::Approx(0.5f).margin(1.0e-4f));
    CHECK(left[700] == Catch::Approx(1.0f).margin(1.0e-4f));
    for (int i = 1; i < 1024; ++i) {
        if (i == 700) continue;
        CHECK(std::abs(left[static_cast<std::size_t>(i)]) < 1.0e-4f);
    }
}

TEST_CASE("convolution handles blocks smaller than a partition", "[convolution]") {
    overlay::reverb::dsp::Convolution convolution;
    convolution.prepare(256);

    std::vector<float> ir(600, 0.0f);
    ir[0] = 1.0f;
    ir[300] = 0.75f;
    convolution.loadIr(ir.data(), ir.data(), static_cast<int>(ir.size()), false, false);

    std::vector<float> left(64, 0.0f);
    std::vector<float> right(64, 0.0f);
    left[0] = 1.0f;
    right[0] = 1.0f;

    std::vector<float> collected;
    for (int block = 0; block < 16; ++block) {
        convolution.process(left.data(), right.data(), 64);
        collected.insert(collected.end(), left.begin(), left.end());
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
    }

    CHECK(collected[0] == Catch::Approx(1.0f).margin(1.0e-4f));
    CHECK(collected[300] == Catch::Approx(0.75f).margin(1.0e-4f));
}

TEST_CASE("reverb render is deterministic", "[reverb]") {
    opk::plugins::OverlayReverbPlugin a;
    opk::plugins::OverlayReverbPlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("reverb render is finite and audible", "[reverb]") {
    opk::plugins::OverlayReverbPlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak <= 4.0f);
}

TEST_CASE("mix changes the render", "[reverb]") {
    opk::plugins::OverlayReverbPlugin a;
    opk::plugins::OverlayReverbPlugin b;
    b.paramChanged(opk::plugins::OverlayReverbPlugin::kMix, 1.0f);
    CHECK(render(a).hash != render(b).hash);
}

TEST_CASE("extreme parameter values stay finite", "[reverb]") {
    for (int p = 0; p < opk::plugins::OverlayReverbPlugin::kNumParams; ++p) {
        opk::plugins::OverlayReverbPlugin plugin;
        plugin.paramChanged(p, plugin.params().info(p).max);
        const Render result = render(plugin, 2);
        INFO("parameter " << p);
        CHECK(result.finite);
        CHECK(result.peak <= 4.0f);
    }
}

TEST_CASE("Nexus algorithm renders finite audible stereo", "[reverb][nexus]") {
    opk::plugins::OverlayReverbPlugin plugin;
    plugin.paramChanged(opk::plugins::OverlayReverbPlugin::kAlgorithm, 1.0f);
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak <= 4.0f);
}

TEST_CASE("Nexus algorithm is deterministic", "[reverb][nexus]") {
    opk::plugins::OverlayReverbPlugin a;
    opk::plugins::OverlayReverbPlugin b;
    a.paramChanged(opk::plugins::OverlayReverbPlugin::kAlgorithm, 1.0f);
    b.paramChanged(opk::plugins::OverlayReverbPlugin::kAlgorithm, 1.0f);
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("Nexus algorithm differs from convolution", "[reverb][nexus]") {
    opk::plugins::OverlayReverbPlugin convolution;
    opk::plugins::OverlayReverbPlugin nexus;
    nexus.paramChanged(opk::plugins::OverlayReverbPlugin::kAlgorithm, 1.0f);
    CHECK(render(convolution).hash != render(nexus).hash);
}

TEST_CASE("Nexus algorithm state round-trips", "[reverb][nexus][state]") {
    opk::plugins::OverlayReverbPlugin source;
    source.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    source.paramChanged(opk::plugins::OverlayReverbPlugin::kAlgorithm, 1.0f);
    source.paramChanged(opk::plugins::OverlayReverbPlugin::kDecay, 7.5f);
    source.paramChanged(opk::plugins::OverlayReverbPlugin::kFreeze, 1.0f);

    std::array<std::byte, 4096> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::OverlayReverbPlugin destination;
    destination.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(opk::plugins::OverlayReverbPlugin::kAlgorithm) ==
          Catch::Approx(1.0f));
    CHECK(destination.paramValue(opk::plugins::OverlayReverbPlugin::kDecay) ==
          Catch::Approx(7.5f));
    CHECK(destination.paramValue(opk::plugins::OverlayReverbPlugin::kFreeze) ==
          Catch::Approx(1.0f));
}

TEST_CASE("reverb exposes IR state and loads through a UI action", "[reverb][ui]") {
    const std::filesystem::path wav = writeTestWav();

    opk::plugins::OverlayReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    const std::string initial = plugin.uiStateJson();
    CHECK(initial.find("\"ir\"") != std::string::npos);
    CHECK(initial.find("\"envelope\":[") != std::string::npos);

    const std::string after = plugin.uiAction("loadIr", wav.string());
    CHECK(after.find("opk_overlay_reverb_test.wav") != std::string::npos);
    CHECK(plugin.irPath() == wav.string());

    // Unknown actions are ignored.
    CHECK(plugin.uiAction("nope", "").empty());

    std::filesystem::remove(wav);
}

TEST_CASE("reverb state round-trips parameters and IR path", "[reverb][state]") {
    const std::filesystem::path wav = writeTestWav();

    opk::plugins::OverlayReverbPlugin source;
    source.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    REQUIRE(source.loadIrFile(wav.string()));
    source.paramChanged(opk::plugins::OverlayReverbPlugin::kMix, 0.75f);
    source.paramChanged(opk::plugins::OverlayReverbPlugin::kOutput, -6.0f);

    std::array<std::byte, 4096> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    opk::plugins::OverlayReverbPlugin destination;
    destination.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    REQUIRE(destination.loadState(reader));
    CHECK(destination.paramValue(opk::plugins::OverlayReverbPlugin::kMix) ==
          Catch::Approx(0.75f));
    CHECK(destination.paramValue(opk::plugins::OverlayReverbPlugin::kOutput) ==
          Catch::Approx(-6.0f));
    CHECK(destination.irPath() == wav.string());

    std::filesystem::remove(wav);
}

TEST_CASE("IR rebuilds race safely with processing", "[reverb][threading]") {
    opk::plugins::OverlayReverbPlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    plugin.paramChanged(opk::plugins::OverlayReverbPlugin::kMix, 1.0f);

    // Message thread: keep rebuilding the convolution engine.
    std::atomic<bool> stop{false};
    std::thread rebuilder([&plugin, &stop] {
        int i = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            plugin.paramChanged(opk::plugins::OverlayReverbPlugin::kReverseIr,
                                (i++ % 2) ? 1.0f : 0.0f);
            std::this_thread::yield();
        }
    });

    // Audio thread: process while the engine is being swapped underneath.
    std::vector<float> left(kBlockSize);
    std::vector<float> right(kBlockSize);
    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = kBlockSize;

    bool finite = true;
    float peak = 0.0f;
    for (int block = 0; block < 120; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            const float t = static_cast<float>((block * kBlockSize + i) / kSampleRate);
            left[static_cast<std::size_t>(i)] = 0.2f * std::sin(2.0f * kPi * 220.0f * t);
            right[static_cast<std::size_t>(i)] = 0.2f * std::sin(2.0f * kPi * 330.0f * t);
        }
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, {});
        for (int i = 0; i < kBlockSize; ++i) {
            const float l = left[static_cast<std::size_t>(i)];
            const float r = right[static_cast<std::size_t>(i)];
            finite = finite && std::isfinite(l) && std::isfinite(r);
            peak = std::max({peak, std::fabs(l), std::fabs(r)});
        }
    }

    stop.store(true, std::memory_order_relaxed);
    rebuilder.join();

    CHECK(finite);
    CHECK(peak > 1.0e-4f);
    CHECK(peak < 4.0f);
}
