// Host-free tests of the AAX audio bridge: the algorithm callback's core
// logic without Pro Tools or an AAX controller.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "HelloAnalog.h"
#include "OpkAaxProcessor.h"

namespace {

struct Fixture {
    opk::examples::HelloAnalog plugin;
    opk::aax::Shared shared;

    Fixture() {
        plugin.prepare(opk::PrepareContext{48000.0, 512});
        shared.plugin = &plugin;
        shared.numParams = plugin.params().size();
        shared.numChannels = 2;
        for (int i = 0; i < shared.numParams; ++i) {
            shared.values[static_cast<std::size_t>(i)].store(plugin.paramValue(i));
        }
    }
};

} // namespace

TEST_CASE("AAX bridge processes separate input and output buffers", "[aax]") {
    Fixture fixture;
    std::vector<float> inL(512, 0.25f);
    std::vector<float> inR(512, -0.25f);
    std::vector<float> outL(512, 0.0f);
    std::vector<float> outR(512, 0.0f);

    const float* input[2] = {inL.data(), inR.data()};
    float* output[2] = {outL.data(), outR.data()};
    std::int32_t bypass = 0;
    const AAX_CSampleRate sampleRate = 48000.0f;

    opk::aax::RenderBlock(fixture.shared, input, output, 512, &bypass, &sampleRate);

    bool finite = true;
    float peak = 0.0f;
    for (float sample : outL) {
        finite = finite && std::isfinite(sample);
        peak = std::max(peak, std::fabs(sample));
    }
    CHECK(finite);
    CHECK(peak > 1e-5f);
    CHECK(inL[0] == 0.25f); // input buffer untouched
}

TEST_CASE("AAX bridge copies through when bypassed", "[aax]") {
    Fixture fixture;
    std::vector<float> inL(64, 0.1f);
    std::vector<float> inR(64, 0.2f);
    std::vector<float> outL(64, 0.0f);
    std::vector<float> outR(64, 0.0f);

    const float* input[2] = {inL.data(), inR.data()};
    float* output[2] = {outL.data(), outR.data()};
    std::int32_t bypass = 1;

    opk::aax::RenderBlock(fixture.shared, input, output, 64, &bypass, nullptr);

    CHECK(outL == inL);
    CHECK(outR == inR);
}

TEST_CASE("AAX bridge applies queued parameter changes", "[aax]") {
    Fixture fixture;
    constexpr int index = opk::examples::HelloAnalog::kCutoff;
    constexpr float target = 1200.0f;

    fixture.shared.values[index].store(target);
    fixture.shared.dirty[index].store(true);

    std::vector<float> inL(64, 0.0f);
    std::vector<float> inR(64, 0.0f);
    std::vector<float> outL(64, 0.0f);
    std::vector<float> outR(64, 0.0f);
    const float* input[2] = {inL.data(), inR.data()};
    float* output[2] = {outL.data(), outR.data()};
    const AAX_CSampleRate sampleRate = 48000.0f;

    opk::aax::RenderBlock(fixture.shared, input, output, 64, nullptr, &sampleRate);

    CHECK(fixture.plugin.paramValue(index) == target);
    CHECK_FALSE(fixture.shared.dirty[index].load());
}

TEST_CASE("AAX bridge tolerates missing output channels", "[aax]") {
    Fixture fixture;
    std::vector<float> inL(32, 0.1f);
    std::vector<float> inR(32, 0.1f);
    const float* input[2] = {inL.data(), inR.data()};
    float* output[2] = {nullptr, nullptr};

    opk::aax::RenderBlock(fixture.shared, input, output, 32, nullptr, nullptr);
    SUCCEED("no crash on a null output buffer");
}

TEST_CASE("AAX chunk round-trips OPK state", "[aax][state]") {
    opk::aax::OpkAaxProcessor source(std::make_unique<opk::examples::HelloAnalog>());
    source.plugin().paramChanged(opk::examples::HelloAnalog::kResonance, 0.8f);

    std::vector<char> storage(sizeof(AAX_SPlugInChunk) + opk::aax::kMaxChunkSize);
    auto* chunk = reinterpret_cast<AAX_SPlugInChunk*>(storage.data());

    std::uint32_t size = 0;
    REQUIRE(source.GetChunkSize(opk::aax::kOpkChunkID, &size) == AAX_SUCCESS);
    CHECK(size > 0);
    REQUIRE(source.GetChunk(opk::aax::kOpkChunkID, chunk) == AAX_SUCCESS);
    CHECK(static_cast<std::uint32_t>(chunk->fSize) == size);
    CHECK(chunk->fChunkID == opk::aax::kOpkChunkID);

    opk::aax::OpkAaxProcessor destination(std::make_unique<opk::examples::HelloAnalog>());
    REQUIRE(destination.SetChunk(opk::aax::kOpkChunkID, chunk) == AAX_SUCCESS);
    CHECK(destination.plugin().paramValue(opk::examples::HelloAnalog::kResonance) ==
          Catch::Approx(0.8f));

    // A future chunk version is rejected rather than misparsed.
    chunk->fVersion = 99;
    CHECK(destination.SetChunk(opk::aax::kOpkChunkID, chunk) == AAX_ERROR_MALFORMED_CHUNK);
}
