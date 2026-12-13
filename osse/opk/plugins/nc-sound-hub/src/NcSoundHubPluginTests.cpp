// Host-free tests for NcSoundHub. Replace with the port's real suite.

#include <cmath>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "NcSoundHubPlugin.h"

TEST_CASE("nc-sound-hub registers its parameters", "[nc-sound-hub]") {
    opk::plugins::NcSoundHubPlugin plugin;
    REQUIRE(plugin.params().size() > 0);
    CHECK(plugin.info().uniqueId == opk::generated::kPluginUniqueId);
}

TEST_CASE("nc-sound-hub processes a block", "[nc-sound-hub]") {
    opk::plugins::NcSoundHubPlugin plugin;
    plugin.prepare(opk::PrepareContext{48000.0, 512});

    std::vector<float> left(512, 0.0f);
    std::vector<float> right(512, 0.0f);
    float* channels[2] = {left.data(), right.data()};

    opk::ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = 512;
    plugin.process(context, opk::AudioBlock{channels, 2, 512}, {});

    for (int i = 0; i < 512; ++i) {
        CHECK(std::isfinite(left[static_cast<std::size_t>(i)]));
        CHECK(std::isfinite(right[static_cast<std::size_t>(i)]));
    }
}
