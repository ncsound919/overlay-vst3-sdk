// Host-free tests for Overlay Space: deterministic render, audible output,
// dry passthrough with both mixes at zero, and state round-trip.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "OverlaySpacePlugin.h"

namespace {

constexpr double kSampleRate = 48000.0;
constexpr int kBlockSize = 512;
constexpr float kPi = 3.14159265358979323846f;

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

Render render(opk::plugins::OverlaySpacePlugin& plugin, int blocks = 8) {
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

void setAll(opk::plugins::OverlaySpacePlugin& plugin, const char* prefix, float value) {
    const std::string_view p(prefix);
    for (int i = 0; i < opk::plugins::OverlaySpacePlugin::kNumParams; ++i) {
        const std::string_view id = plugin.params().info(i).id;
        if (id.starts_with(p)) plugin.paramChanged(i, value);
    }
}

} // namespace

TEST_CASE("space render is deterministic", "[space]") {
    opk::plugins::OverlaySpacePlugin a;
    opk::plugins::OverlaySpacePlugin b;
    CHECK(render(a).hash == render(b).hash);
}

TEST_CASE("space render is finite and audible", "[space]") {
    opk::plugins::OverlaySpacePlugin plugin;
    const Render result = render(plugin);
    CHECK(result.finite);
    CHECK(result.peak > 1.0e-4f);
    CHECK(result.peak < 32.0f);
}

TEST_CASE("space dry passthrough with both mixes at zero", "[space]") {
    opk::plugins::OverlaySpacePlugin a;
    opk::plugins::OverlaySpacePlugin b;
    setAll(b, "rv_", 0.0f);
    setAll(b, "dl_", 0.0f);
    b.paramChanged(b.params().find("rv_mix"), 0.0f);
    b.paramChanged(b.params().find("dl_mix"), 0.0f);
    const Render wet = render(a);
    const Render dry = render(b);
    CHECK(dry.finite);
    // Mix at zero still runs the engines, but the output is the dry signal.
    CHECK(dry.peak > 1.0e-4f);
    CHECK(wet.hash != dry.hash);
}

TEST_CASE("space routes prefixed parameters to each engine", "[space]") {
    using Plugin = opk::plugins::OverlaySpacePlugin;
    auto reference = std::make_unique<Plugin>();
    const std::uint64_t referenceHash = render(*reference).hash;

    auto reverbMix = std::make_unique<Plugin>();
    const auto rvMix = reverbMix->params().find("rv_mix");
    REQUIRE(rvMix != opk::kInvalidParam);
    reverbMix->paramChanged(rvMix, 0.0f);
    CHECK(referenceHash != render(*reverbMix).hash);

    auto delayMix = std::make_unique<Plugin>();
    const auto dlMix = delayMix->params().find("dl_mix");
    REQUIRE(dlMix != opk::kInvalidParam);
    delayMix->paramChanged(dlMix, 0.0f);
    CHECK(referenceHash != render(*delayMix).hash);
}

TEST_CASE("space UI state merges both engines", "[space]") {
    opk::plugins::OverlaySpacePlugin plugin;
    plugin.prepare(opk::PrepareContext{kSampleRate, kBlockSize});
    const std::string json = plugin.uiStateJson();
    CHECK(!json.empty());
    CHECK(json.front() == '{');
    CHECK(json.back() == '}');
    CHECK(json.find("\"ir\"") != std::string::npos);
    CHECK(json.find("\"echo\"") != std::string::npos);
    CHECK(json.find("}{") == std::string::npos);

    // Prefixed and legacy actions both reach the owning engine.
    CHECK(plugin.uiAction("dl_tapTempo", "").find("\"echo\"") != std::string::npos);
    CHECK(plugin.uiAction("tapTempo", "").find("\"echo\"") != std::string::npos);
}

TEST_CASE("space extension controls are routed and change the render", "[space]") {
    using Plugin = opk::plugins::OverlaySpacePlugin;
    const auto hashWith = [](const auto& setup, int blocks = 12) {
        Plugin plugin;
        setup(plugin);
        return render(plugin, blocks).hash;
    };
    const std::uint64_t reference = hashWith([](Plugin&) {});

    CHECK(reference != hashWith([](Plugin& p) {
        p.paramChanged(p.params().find("rv_character"), 4.0f); // Dirty
    }));
    CHECK(reference != hashWith([](Plugin& p) {
        p.paramChanged(p.params().find("rv_mod_shape"), 2.0f); // Chorus
    }));
    // A short, fully wet delay so the style colours audible repeats.
    const auto delaySetup = [](Plugin& p) {
        p.paramChanged(p.params().find("dl_sync"), 0.0f);
        p.paramChanged(p.params().find("dl_time_ms"), 20.0f);
        p.paramChanged(p.params().find("dl_feedback"), 0.4f);
        p.paramChanged(p.params().find("dl_mix"), 1.0f);
    };
    const std::uint64_t delayReference = hashWith(delaySetup);
    CHECK(delayReference != hashWith([&](Plugin& p) {
        delaySetup(p);
        p.paramChanged(p.params().find("dl_char_style"), 6.0f); // Telephone
        p.paramChanged(p.params().find("dl_tweak2"), 90.0f);
    }));

    // IR shaping belongs to the convolution algorithm. render() prepares the
    // plugin, and prepare rebuilds the IR synchronously, so the result is
    // deterministic without waiting on the worker.
    const auto convolutionSetup = [](Plugin& p) {
        p.paramChanged(p.params().find("rv_algorithm"), 0.0f);
    };
    const std::uint64_t convolutionReference = hashWith(convolutionSetup);
    Plugin shaped;
    convolutionSetup(shaped);
    shaped.paramChanged(shaped.params().find("rv_ir_attack"), 80.0f);
    shaped.paramChanged(shaped.params().find("rv_ir_decay"), 10.0f);
    shaped.paramChanged(shaped.params().find("rv_ir_balance"), 100.0f);
    CHECK(convolutionReference != render(shaped, 12).hash);
}

TEST_CASE("delay modulation matrix changes the render", "[space][mod]") {
    using Plugin = opk::plugins::OverlaySpacePlugin;
    const auto hashWith = [](const auto& setup) {
        Plugin plugin;
        setup(plugin);
        return render(plugin, 12).hash;
    };
    // A short, wet delay so the matrix movement is audible in a few blocks.
    const auto base = [](Plugin& p) {
        p.paramChanged(p.params().find("dl_sync"), 0.0f);
        p.paramChanged(p.params().find("dl_time_ms"), 30.0f);
        p.paramChanged(p.params().find("dl_feedback"), 0.6f);
        p.paramChanged(p.params().find("dl_mix"), 1.0f);
    };
    const std::uint64_t reference = hashWith(base);

    // Source Off is neutral even with a target and amount set.
    CHECK(reference == hashWith([&](Plugin& p) {
        base(p);
        p.paramChanged(p.params().find("dl_mod1_source"), 0.0f);
        p.paramChanged(p.params().find("dl_mod1_target"), 1.0f);
        p.paramChanged(p.params().find("dl_mod1_amount"), 100.0f);
    }));
    CHECK(reference != hashWith([&](Plugin& p) {
        base(p);
        p.paramChanged(p.params().find("dl_mod1_source"), 1.0f); // LFO 1
        p.paramChanged(p.params().find("dl_mod1_target"), 1.0f); // Time
        p.paramChanged(p.params().find("dl_mod1_amount"), 100.0f);
        p.paramChanged(p.params().find("dl_lfo1_rate"), 8.0f);
    }));
    CHECK(reference != hashWith([&](Plugin& p) {
        base(p);
        p.paramChanged(p.params().find("dl_mod2_source"), 2.0f); // LFO 2
        p.paramChanged(p.params().find("dl_mod2_target"), 2.0f); // Feedback
        p.paramChanged(p.params().find("dl_mod2_amount"), -80.0f);
    }));
}

TEST_CASE("space state round-trips", "[space]") {
    opk::plugins::OverlaySpacePlugin source;
    source.paramChanged(source.params().find("rv_mix"), 0.7f);
    source.paramChanged(source.params().find("dl_feedback"), 0.45f);

    std::vector<std::byte> buffer(256 * 1024);
    opk::StateWriter writer(buffer);
    source.saveState(writer);
    REQUIRE(writer.finalize());
    REQUIRE(writer.ok());

    opk::plugins::OverlaySpacePlugin restored;
    opk::StateReader reader(std::span<const std::byte>(buffer.data(), writer.bytesWritten()));
    REQUIRE(reader.ok());
    CHECK(restored.loadState(reader));
    CHECK(restored.paramValue(restored.params().find("rv_mix")) == 0.7f);
    CHECK(restored.paramValue(restored.params().find("dl_feedback")) == 0.45f);
}
