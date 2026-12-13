// Host-free tests for Smokinmelody. Replace with the port's real suite.

#include <cmath>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "SmokinmelodyPlugin.h"

TEST_CASE("smokinmelody registers its parameters", "[smokinmelody]") {
    opk::plugins::SmokinmelodyPlugin plugin;
    REQUIRE(plugin.params().size() > 0);
    CHECK(plugin.info().uniqueId == opk::generated::kPluginUniqueId);
}

TEST_CASE("smokinmelody processes a block", "[smokinmelody]") {
    opk::plugins::SmokinmelodyPlugin plugin;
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
