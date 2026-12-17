// End-to-end test of the OPK core contract through a real analog DSP chain:
// parameter registry, sample-accurate events, smoothing, process, state,
// determinism and finiteness.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "HelloAnalog.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr int kBlocks = 8;
constexpr float kPi = 3.14159265358979323846f;

struct Render {
    std::vector<float> interleaved;
    std::uint64_t hash = 1469598103934665603ull;
};

void hashBytes(std::uint64_t& hash, const void* data, std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
}

Render render(opk::examples::HelloAnalog& plugin, std::uint32_t eventParam = 0xFFFFFFFFu,
              float eventValue = 0.0f) {
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

    Render result;
    result.interleaved.resize(static_cast<std::size_t>(kBlocks) * kBlockSize * 2);
    std::vector<float> left(kBlockSize), right(kBlockSize);

    for (int block = 0; block < kBlocks; ++block) {
        opk::EventList events;
        if (block == 2 && eventParam != 0xFFFFFFFFu) {
            opk::Event event;
            event.type = opk::EventType::ParamValue;
            event.sampleOffset = 123;
            event.param = static_cast<std::int32_t>(eventParam);
            event.value = eventValue;
            CHECK(events.add(event));
        }

        for (int i = 0; i < kBlockSize; ++i) {
            const float t = static_cast<float>((block * kBlockSize + i) / kSampleRate);
            left[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * kPi * 220.0f * t);
            right[static_cast<std::size_t>(i)] = 0.25f * std::sin(2.0f * kPi * 330.0f * t);
        }

        float* channels[2] = {left.data(), right.data()};
        const opk::AudioBlock audio{channels, 2, kBlockSize};

        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        context.samplePosition = static_cast<std::int64_t>(block) * kBlockSize;
        plugin.process(context, audio, events.view());

        for (int i = 0; i < kBlockSize; ++i) {
            result.interleaved[static_cast<std::size_t>(block) * kBlockSize * 2 + i * 2] =
                left[static_cast<std::size_t>(i)];
            result.interleaved[static_cast<std::size_t>(block) * kBlockSize * 2 + i * 2 + 1] =
                right[static_cast<std::size_t>(i)];
        }
        hashBytes(result.hash, left.data(), sizeof(float) * left.size());
        hashBytes(result.hash, right.data(), sizeof(float) * right.size());
    }
    return result;
}

} // namespace

TEST_CASE("hello analog parameter registry", "[example][params]") {
    opk::examples::HelloAnalog plugin;
    CHECK(plugin.params().size() == opk::examples::HelloAnalog::kNumParams);
    CHECK(plugin.params().find("cutoff") == opk::examples::HelloAnalog::kCutoff);
    CHECK(plugin.params().find(opk::stableParamId("drive")) == opk::examples::HelloAnalog::kDrive);
    CHECK(plugin.params().find("nope") == opk::kInvalidParam);

    const auto& cutoff = plugin.params().info(opk::examples::HelloAnalog::kCutoff);
    CHECK(std::strcmp(cutoff.unit.data(), "Hz") == 0);
    CHECK(std::fabs(cutoff.normalise(cutoff.min) - 0.0f) < 1e-6f);
    CHECK(std::fabs(cutoff.normalise(cutoff.max) - 1.0f) < 1e-6f);
    CHECK(std::fabs(cutoff.denormalise(0.5f) - 0.5f * (cutoff.min + cutoff.max)) < 1e-3f);
}

TEST_CASE("hello analog output is finite and audible", "[example][dsp]") {
    opk::examples::HelloAnalog plugin;
    const Render render1 = render(plugin);

    float peak = 0.0f;
    bool finite = true;
    for (float sample : render1.interleaved) {
        finite = finite && std::isfinite(sample);
        peak = std::max(peak, std::fabs(sample));
    }
    CHECK(finite);
    CHECK(peak > 1e-4f);
    CHECK(peak <= 1.5f); // output stage rails near +/-1
}

TEST_CASE("hello analog render is deterministic", "[example][dsp]") {
    opk::examples::HelloAnalog a;
    opk::examples::HelloAnalog b;
    const Render ra = render(a);
    const Render rb = render(b);

    CHECK(ra.hash == rb.hash);
    CHECK(ra.interleaved.size() == rb.interleaved.size());
    CHECK(std::memcmp(ra.interleaved.data(), rb.interleaved.data(),
                      sizeof(float) * ra.interleaved.size()) == 0);
}

TEST_CASE("parameter events change the sound", "[example][events]") {
    opk::examples::HelloAnalog a;
    opk::examples::HelloAnalog b;
    const Render dark = render(a, opk::examples::HelloAnalog::kCutoff, 0.05f);
    const Render bright = render(b, opk::examples::HelloAnalog::kCutoff, 0.95f);
    CHECK(dark.hash != bright.hash);
}

TEST_CASE("hello analog state round trip", "[example][state]") {
    opk::examples::HelloAnalog source;
    source.paramChanged(opk::examples::HelloAnalog::kResonance, 0.8f);
    source.paramChanged(opk::examples::HelloAnalog::kLevel, -6.0f);

    std::array<std::byte, 512> buffer{};
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    CHECK(writer.finalize());

    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    CHECK(reader.ok());

    opk::examples::HelloAnalog destination;
    CHECK(destination.loadState(reader));
    CHECK(std::fabs(destination.target(opk::examples::HelloAnalog::kResonance) - 0.8f) < 1e-6f);
    CHECK(std::fabs(destination.target(opk::examples::HelloAnalog::kLevel) - (-6.0f)) < 1e-6f);
}

TEST_CASE("hello analog publishes output meters", "[example][meters]") {
    opk::examples::HelloAnalog plugin;
    CHECK(plugin.meters().size() == 2);

    const opk::MeterIndex left = plugin.meters().find("out.l");
    const opk::MeterIndex right = plugin.meters().find("out.r");
    CHECK(left != opk::kInvalidMeter);
    CHECK(right != opk::kInvalidMeter);

    render(plugin);

    const float leftValue = plugin.meters().value(left);
    const float rightValue = plugin.meters().value(right);
    CHECK(std::isfinite(leftValue));
    CHECK(std::isfinite(rightValue));
    CHECK(leftValue > -60.0f);
    CHECK(rightValue > -60.0f);
    CHECK(plugin.meters().normalised(left) >= 0.0f);
    CHECK(plugin.meters().normalised(left) <= 1.0f);

    plugin.reset();
    CHECK(std::fabs(plugin.meters().value(left) - plugin.meters().info(left).min) < 1e-6f);
}

TEST_CASE("hello analog edge cases stay finite", "[example][edge]") {
    using opk::examples::HelloAnalog;

    HelloAnalog plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, 1});

    opk::ProcessContext context;
    context.sampleRate = kSampleRate;
    context.maxBlockSize = 1;

    // Mono, one sample.
    float mono = 0.5f;
    float* monoChannels[1] = {&mono};
    plugin.process(context, opk::AudioBlock{monoChannels, 1, 1}, {});
    CHECK(std::isfinite(mono));

    // Zero frames is a no-op, not a crash.
    plugin.process(context, opk::AudioBlock{monoChannels, 1, 0}, {});
    CHECK(std::isfinite(mono));

    // Invalid block is ignored.
    plugin.process(context, opk::AudioBlock{}, {});

    // Out-of-range parameter events are ignored.
    opk::EventList events;
    opk::Event bad;
    bad.type = opk::EventType::ParamValue;
    bad.param = 9999;
    bad.value = 0.5f;
    CHECK(events.add(bad));
    plugin.process(context, opk::AudioBlock{monoChannels, 1, 1}, events.view());
    CHECK(std::isfinite(mono));

    // Extreme but legal parameter values stay finite and bounded.
    for (float normalised : {0.0f, 1.0f}) {
        for (int p = 0; p < HelloAnalog::kNumParams; ++p) {
            plugin.paramChanged(p, plugin.params().denormalise(p, normalised));
        }
        plugin.reset();

        float sample = 0.9f;
        float* channels[1] = {&sample};
        for (int i = 0; i < 256; ++i) {
            plugin.process(context, opk::AudioBlock{channels, 1, 1}, {});
        }
        CHECK(std::isfinite(sample));
        CHECK(std::fabs(sample) <= 1.5f);
    }

    // Invalid indices are ignored.
    plugin.paramChanged(-1, 0.5f);
    plugin.paramChanged(HelloAnalog::kNumParams, 0.5f);
}

TEST_CASE("sidechain bus keys the filter", "[example][buses]") {
    const auto renderWithSidechain = [](bool withSidechain) {
        opk::examples::HelloAnalog plugin;
        plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});

        std::vector<float> left(kBlockSize);
        std::vector<float> right(kBlockSize);
        std::vector<float> keyLeft(kBlockSize);
        std::vector<float> keyRight(kBlockSize);
        for (int i = 0; i < kBlockSize; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
            // 6 kHz sits above the 1.8 kHz default cutoff: opening the filter
            // is visible as more energy.
            left[static_cast<std::size_t>(i)] = 0.1f * std::sin(2.0f * kPi * 6000.0f * t);
            right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
            keyLeft[static_cast<std::size_t>(i)] = 0.8f * std::sin(2.0f * kPi * 1000.0f * t);
            keyRight[static_cast<std::size_t>(i)] = keyLeft[static_cast<std::size_t>(i)];
        }

        float* mainChannels[2] = {left.data(), right.data()};
        float* keyChannels[2] = {keyLeft.data(), keyRight.data()};
        std::array<opk::AudioBlock, 2> inputs{
            opk::AudioBlock{mainChannels, 2, kBlockSize},
            withSidechain ? opk::AudioBlock{keyChannels, 2, kBlockSize} : opk::AudioBlock{},
        };
        std::array<opk::AudioBlock, 1> outputs{opk::AudioBlock{mainChannels, 2, kBlockSize}};
        const opk::AudioBuses buses{{inputs.data(), inputs.size()},
                                    {outputs.data(), outputs.size()}};

        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        opk::EventList events;
        plugin.processBuses(context, buses, events.view());

        double energy = 0.0;
        for (float sample : left) energy += static_cast<double>(sample) * sample;
        return energy;
    };

    // The keyed block opens the filter, so it passes more of the 6 kHz tone.
    const double keyed = renderWithSidechain(true);
    const double plain = renderWithSidechain(false);
    CHECK(keyed > plain);
}

TEST_CASE("modulation lfo offsets the cutoff through applyModulation", "[example][modulation]") {
    opk::examples::HelloAnalog plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    REQUIRE(plugin.modulation() != nullptr);

    const auto renderBlock = [&] {
        std::vector<float> left(kBlockSize);
        std::vector<float> right(kBlockSize);
        for (int i = 0; i < kBlockSize; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSampleRate);
            left[static_cast<std::size_t>(i)] = 0.1f * std::sin(2.0f * kPi * 6000.0f * t);
            right[static_cast<std::size_t>(i)] = left[static_cast<std::size_t>(i)];
        }
        float* channels[2] = {left.data(), right.data()};
        opk::EventList events;
        opk::applyModulation(plugin, events, kBlockSize, kSampleRate);
        opk::ProcessContext context;
        context.sampleRate = kSampleRate;
        context.maxBlockSize = kBlockSize;
        plugin.process(context, opk::AudioBlock{channels, 2, kBlockSize}, events.view());
        return left;
    };

    // Identical input; only the LFO clock advances between blocks.
    const std::vector<float> first = renderBlock();
    const std::vector<float> second = renderBlock();
    CHECK(first != second);
}
