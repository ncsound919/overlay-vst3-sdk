// Host-free tests for the Tone Wheel OPK example plugin: parameter registry,
// deterministic render, audibility, drawbar/drive response, mix law, extremes,
// state round-trip, mono equivalence and block-size independence.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "ToneWheelPlugin.h"

namespace {

using Plugin = opk::plugins::ToneWheelPlugin;

constexpr double kSampleRate = 48000.0;
constexpr float kPi = 3.14159265358979323846f;

struct RenderOptions {
    int totalFrames = 4096;
    std::vector<int> blockSizes{256};
    int channels = 2;
    float toneL = 220.0f;
    float toneR = 330.0f;
    float amplitude = 0.25f;
};

struct Render {
    std::uint64_t hashLeft = 1469598103934665603ull;
    std::uint64_t hashRight = 1469598103934665603ull;
    bool finite = true;
    float peak = 0.0f;
    double rms = 0.0;
};

void hashFloat(std::uint64_t& hash, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    for (int i = 0; i < 4; ++i) {
        hash ^= (bits >> (8 * i)) & 0xFFu;
        hash *= 1099511628211ull;
    }
}

Render render(Plugin& plugin, const RenderOptions& options = {}) {
    plugin.prepare(opk::PrepareContext{kSampleRate, 256});

    const int blockSize =
        *std::max_element(options.blockSizes.begin(), options.blockSizes.end());
    std::vector<float> left(static_cast<std::size_t>(blockSize));
    std::vector<float> right(static_cast<std::size_t>(blockSize));

    Render result;
    double energy = 0.0;
    int position = 0;
    std::size_t blockIndex = 0;

    while (position < options.totalFrames) {
        const int requested = options.blockSizes[blockIndex % options.blockSizes.size()];
        const int frames = std::min(requested, options.totalFrames - position);

        for (int i = 0; i < frames; ++i) {
            const float t = static_cast<float>(position + i) / static_cast<float>(kSampleRate);
            left[static_cast<std::size_t>(i)] =
                options.amplitude * std::sin(2.0f * kPi * options.toneL * t);
            right[static_cast<std::size_t>(i)] =
                options.amplitude * std::sin(2.0f * kPi * options.toneR * t);
        }

        float* channels[2] = {left.data(), right.data()};
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = blockSize;
        plugin.process(context, opk::AudioBlock{channels, options.channels, frames}, {});

        for (int i = 0; i < frames; ++i) {
            const float l = left[static_cast<std::size_t>(i)];
            result.finite = result.finite && std::isfinite(l);
            result.peak = std::max(result.peak, std::fabs(l));
            energy += static_cast<double>(l) * static_cast<double>(l);
            hashFloat(result.hashLeft, l);

            if (options.channels > 1) {
                const float r = right[static_cast<std::size_t>(i)];
                result.finite = result.finite && std::isfinite(r);
                result.peak = std::max(result.peak, std::fabs(r));
                energy += static_cast<double>(r) * static_cast<double>(r);
                hashFloat(result.hashRight, r);
            }
        }

        position += frames;
        ++blockIndex;
    }

    const double samples =
        static_cast<double>(options.totalFrames) * static_cast<double>(options.channels);
    result.rms = std::sqrt(energy / std::max(1.0, samples));
    return result;
}

} // namespace

TEST_CASE("tone wheel parameter registry", "[tone-wheel]") {
    Plugin plugin;
    CHECK(plugin.params().size() == Plugin::kNumParams);
    CHECK(plugin.meters().size() == 2);

    CHECK(std::string(plugin.params().info(Plugin::kBass).id) == "bass");
    CHECK(std::string(plugin.params().info(Plugin::kMid).id) == "mid");
    CHECK(std::string(plugin.params().info(Plugin::kTreble).id) == "treble");
    CHECK(std::string(plugin.params().info(Plugin::kDrive).id) == "drive");
    CHECK(std::string(plugin.params().info(Plugin::kMix).id) == "mix");
    CHECK(std::string(plugin.params().info(Plugin::kOutput).id) == "output");

    for (int p = 0; p < Plugin::kNumParams; ++p) {
        INFO("parameter " << p);
        CHECK(plugin.params().find(plugin.params().info(p).id) == p);
        CHECK(plugin.paramValue(p) == Catch::Approx(plugin.params().info(p).defaultValue));
    }

    CHECK(std::string(plugin.info().name) == "Tone Wheel");
    CHECK_FALSE(plugin.info().isInstrument);
}

TEST_CASE("tone wheel render is deterministic", "[tone-wheel]") {
    Plugin a;
    Plugin b;
    const RenderOptions options{2048, {64, 256, 100}, 2, 220.0f, 330.0f, 0.25f};
    const Render first = render(a, options);
    const Render second = render(b, options);
    CHECK(first.hashLeft == second.hashLeft);
    CHECK(first.hashRight == second.hashRight);
}

TEST_CASE("tone wheel render is finite and audible", "[tone-wheel]") {
    Plugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak < 8.0f);
    CHECK(result.rms > 1.0e-5);
}

TEST_CASE("drawbar tone controls boost their band", "[tone-wheel]") {
    auto rmsAt = [](float frequency, int param, float value) {
        Plugin plugin;
        plugin.paramChanged(Plugin::kDrive, 0.0f);
        plugin.paramChanged(param, value);
        RenderOptions options;
        options.totalFrames = 8192;
        options.toneL = frequency;
        options.toneR = frequency;
        return render(plugin, options).rms;
    };

    // +12 dB on each drawbar must raise the level in its own band by a
    // clearly measurable amount, and leave a band far away nearly alone.
    const double bassFlat = rmsAt(100.0f, Plugin::kBass, 0.0f);
    const double bassBoost = rmsAt(100.0f, Plugin::kBass, 12.0f);
    CHECK(bassBoost > bassFlat * 2.5);

    const double midFlat = rmsAt(1000.0f, Plugin::kMid, 0.0f);
    const double midBoost = rmsAt(1000.0f, Plugin::kMid, 12.0f);
    CHECK(midBoost > midFlat * 2.5);

    const double trebleFlat = rmsAt(8000.0f, Plugin::kTreble, 0.0f);
    const double trebleBoost = rmsAt(8000.0f, Plugin::kTreble, 12.0f);
    CHECK(trebleBoost > trebleFlat * 2.5);

    const double trebleAtBass = rmsAt(100.0f, Plugin::kTreble, 12.0f);
    CHECK(trebleAtBass < bassFlat * 1.5);
}

TEST_CASE("drive changes the render", "[tone-wheel]") {
    Plugin clean;
    clean.paramChanged(Plugin::kDrive, 0.0f);
    Plugin pushed;
    pushed.paramChanged(Plugin::kDrive, 0.9f);
    const RenderOptions options{2048, {256}, 2, 220.0f, 330.0f, 0.25f};
    const Render a = render(clean, options);
    const Render b = render(pushed, options);
    CHECK(a.hashLeft != b.hashLeft);
    CHECK(b.finite);
    CHECK(b.peak < 8.0f);
}

TEST_CASE("mix at zero is a bypass", "[tone-wheel]") {
    Plugin plugin;
    plugin.paramChanged(Plugin::kMix, 0.0f);
    plugin.paramChanged(Plugin::kBass, 12.0f);
    plugin.paramChanged(Plugin::kDrive, 0.8f);

    const RenderOptions options{2048, {256}, 2, 220.0f, 330.0f, 0.25f};
    const Render result = render(plugin, options);

    // The dry path is untouched, so the hashed output must equal the input.
    std::uint64_t inputHash = 1469598103934665603ull;
    for (int i = 0; i < options.totalFrames; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
        hashFloat(inputHash, options.amplitude * std::sin(2.0f * kPi * options.toneL * t));
    }
    CHECK(result.hashLeft == inputHash);
}

TEST_CASE("parameter events are applied", "[tone-wheel]") {
    Plugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, 256});

    std::vector<float> left(256, 0.25f);
    std::vector<float> right(256, 0.25f);
    float* channels[2] = {left.data(), right.data()};
    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = 256;

    opk::Event event;
    event.type = opk::EventType::ParamValue;
    event.sampleOffset = 100;
    event.param = Plugin::kTreble;
    event.value = 1.0f; // +18 dB, normalised
    const opk::Event events[1] = {event};

    plugin.process(context, opk::AudioBlock{channels, 2, 256}, events);
    CHECK(plugin.paramValue(Plugin::kTreble) == Catch::Approx(18.0f));
}

TEST_CASE("extreme parameter values stay finite", "[tone-wheel]") {
    Plugin meta;
    for (int p = 0; p < Plugin::kNumParams; ++p) {
        for (const float value : {meta.params().info(p).min, meta.params().info(p).max}) {
            Plugin plugin;
            plugin.paramChanged(p, value);
            const Render result = render(plugin, RenderOptions{1024, {128}, 2});
            INFO("parameter " << p << " = " << value);
            CHECK(result.finite);
            CHECK(result.peak < 32.0f);
        }
    }
}

TEST_CASE("tone wheel state round-trips", "[tone-wheel]") {
    Plugin source;
    source.paramChanged(Plugin::kBass, -7.5f);
    source.paramChanged(Plugin::kMid, 4.0f);
    source.paramChanged(Plugin::kTreble, 9.5f);
    source.paramChanged(Plugin::kDrive, 0.65f);
    source.paramChanged(Plugin::kMix, 0.35f);
    source.paramChanged(Plugin::kOutput, -3.0f);

    std::array<std::byte, 4096> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());

    Plugin destination;
    REQUIRE(destination.loadState(reader));
    for (int p = 0; p < Plugin::kNumParams; ++p) {
        INFO("parameter " << p);
        CHECK(destination.paramValue(p) == Catch::Approx(source.paramValue(p)));
    }
}

TEST_CASE("mono processing matches the stereo left channel", "[tone-wheel]") {
    RenderOptions options{2048, {64, 256}, 2};
    Plugin stereo;
    const Render stereoRender = render(stereo, options);

    options.channels = 1;
    Plugin mono;
    const Render monoRender = render(mono, options);

    CHECK(monoRender.hashLeft == stereoRender.hashLeft);
    CHECK(monoRender.finite);
}

TEST_CASE("block size does not change the render", "[tone-wheel]") {
    Plugin reference;
    reference.paramChanged(Plugin::kBass, 6.0f);
    reference.paramChanged(Plugin::kDrive, 0.5f);
    const std::uint64_t expected =
        render(reference, RenderOptions{4096, {256}, 2}).hashLeft;

    for (const std::vector<int>& sizes :
         {std::vector<int>{32}, std::vector<int>{64, 1, 257}, std::vector<int>{512},
          std::vector<int>{1024}}) {
        Plugin plugin;
        plugin.paramChanged(Plugin::kBass, 6.0f);
        plugin.paramChanged(Plugin::kDrive, 0.5f);
        INFO("block sizes " << sizes.front());
        CHECK(render(plugin, RenderOptions{4096, sizes, 2}).hashLeft == expected);
    }
}
