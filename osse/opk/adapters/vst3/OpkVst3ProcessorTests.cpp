// Integration tests for the OPK <-> VST3 bridge, with a mock host.
//
// Proves the live bridge without a DAW:
//   UI gesture -> beginEdit/performEdit/endEdit on the host
//   host automation (setParamNormalized and process queues) -> uiTickMessage
//   init message carries plugin identity, parameters and meters

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <vector>

#include <nlohmann/json.hpp>

#include "HelloAnalog.h"
#include "opk_params.generated.h"
#include "OpkVst3Processor.h"
#include "Vst3ParamId.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"

namespace {

using namespace Steinberg;

template <typename Interface>
struct TestUnknown : public Interface {
    tresult PLUGIN_API queryInterface(const TUID, void** obj) override {
        if (obj) *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }
};

struct MockHandler final : public TestUnknown<Vst::IComponentHandler> {
    struct Call {
        int kind; // 0 begin, 1 perform, 2 end
        Vst::ParamID id;
        double value;
    };
    std::vector<Call> calls;

    tresult PLUGIN_API beginEdit(Vst::ParamID id) override {
        calls.push_back({0, id, 0.0});
        return kResultOk;
    }
    tresult PLUGIN_API performEdit(Vst::ParamID id, Vst::ParamValue value) override {
        calls.push_back({1, id, value});
        return kResultOk;
    }
    tresult PLUGIN_API endEdit(Vst::ParamID id) override {
        calls.push_back({2, id, 0.0});
        return kResultOk;
    }
    tresult PLUGIN_API restartComponent(int32) override { return kResultOk; }
};

struct TestParamQueue final : public TestUnknown<Vst::IParamValueQueue> {
    struct Point {
        int32 offset;
        Vst::ParamValue value;
    };

    explicit TestParamQueue(Vst::ParamID id) : id_(id) {}

    Vst::ParamID PLUGIN_API getParameterId() override { return id_; }
    int32 PLUGIN_API getPointCount() override { return static_cast<int32>(points_.size()); }
    tresult PLUGIN_API getPoint(int32 index, int32& offset, Vst::ParamValue& value) override {
        if (index < 0 || index >= static_cast<int32>(points_.size())) return kResultFalse;
        offset = points_[static_cast<std::size_t>(index)].offset;
        value = points_[static_cast<std::size_t>(index)].value;
        return kResultTrue;
    }
    tresult PLUGIN_API addPoint(int32 offset, Vst::ParamValue value, int32& index) override {
        index = static_cast<int32>(points_.size());
        points_.push_back({offset, value});
        return kResultTrue;
    }

    void add(int32 offset, Vst::ParamValue value) {
        int32 index = 0;
        addPoint(offset, value, index);
    }

  private:
    Vst::ParamID id_;
    std::vector<Point> points_;
};

struct TestParamChanges final : public TestUnknown<Vst::IParameterChanges> {
    std::vector<Vst::IParamValueQueue*> queues;

    int32 PLUGIN_API getParameterCount() override { return static_cast<int32>(queues.size()); }
    Vst::IParamValueQueue* PLUGIN_API getParameterData(int32 index) override {
        return index >= 0 && index < static_cast<int32>(queues.size()) ? queues[static_cast<std::size_t>(index)]
                                                                      : nullptr;
    }
    Vst::IParamValueQueue* PLUGIN_API addParameterData(const Vst::ParamID&, int32& index) override {
        index = -1;
        return nullptr;
    }
};

struct Fixture {
    std::unique_ptr<opk::vst3::OpkVst3Processor> processor;
    MockHandler* handler = nullptr;

    Fixture() {
        processor = std::make_unique<opk::vst3::OpkVst3Processor>(
            std::make_unique<opk::examples::HelloAnalog>());
        REQUIRE(processor->initialize(nullptr) == kResultOk);
        handler = new MockHandler();
        processor->setComponentHandler(handler);
    }

    ~Fixture() { processor->terminate(); }
};

} // namespace

TEST_CASE("UI gesture becomes one host automation gesture", "[vst3][bridge]") {
    Fixture fixture;
    const auto tag = opk::vst3::vst3ParamId("cutoff");

    fixture.processor->uiParamBegin("cutoff");
    fixture.processor->uiParamSet("cutoff", 0.5f);
    fixture.processor->uiParamEnd("cutoff");

    REQUIRE(fixture.handler->calls.size() == 3);
    CHECK(fixture.handler->calls[0].kind == 0);
    CHECK(fixture.handler->calls[0].id == tag);
    CHECK(fixture.handler->calls[1].kind == 1);
    CHECK(fixture.handler->calls[1].id == tag);
    CHECK(fixture.handler->calls[1].value == 0.5);
    CHECK(fixture.handler->calls[2].kind == 2);
}

TEST_CASE("UI parameter set updates the OPK value", "[vst3][bridge]") {
    Fixture fixture;
    const auto tag = opk::vst3::vst3ParamId("level");

    fixture.processor->uiParamSet("level", 0.25f);
    CHECK(fixture.processor->getParamNormalized(tag) == 0.25);
}

TEST_CASE("host parameter change reaches the UI on the next tick", "[vst3][bridge]") {
    Fixture fixture;
    const auto tag = opk::vst3::vst3ParamId("drive");

    fixture.processor->setParamNormalized(tag, 0.75);

    const auto tick = nlohmann::json::parse(fixture.processor->uiTickMessage());
    REQUIRE(tick.contains("changed"));
    REQUIRE(tick["changed"].size() == 1);
    CHECK(tick["changed"][0]["id"] == "drive");
    CHECK(tick["changed"][0]["normalized"].get<double>() == 0.75);

    // Dirty bits are consumed: the next tick is empty.
    const auto next = nlohmann::json::parse(fixture.processor->uiTickMessage());
    CHECK(next["changed"].empty());
}

TEST_CASE("audio-thread automation also reaches the UI", "[vst3][bridge]") {
    Fixture fixture;

    Vst::ProcessSetup setup{};
    setup.sampleRate = 48000.0;
    setup.maxSamplesPerBlock = 64;
    setup.symbolicSampleSize = Vst::kSample32;
    setup.processMode = Vst::kRealtime;
    REQUIRE(fixture.processor->setupProcessing(setup) == kResultOk);
    REQUIRE(fixture.processor->setActive(true) == kResultOk);

    TestParamQueue queue(opk::vst3::vst3ParamId("resonance"));
    queue.add(7, 0.4);
    TestParamChanges changes;
    changes.queues.push_back(&queue);

    float inL[64]{};
    float inR[64]{};
    float outL[64]{};
    float outR[64]{};
    float* inChannels[2] = {inL, inR};
    float* outChannels[2] = {outL, outR};

    Vst::AudioBusBuffers input{};
    input.numChannels = 2;
    input.channelBuffers32 = inChannels;
    Vst::AudioBusBuffers output{};
    output.numChannels = 2;
    output.channelBuffers32 = outChannels;

    Vst::ProcessData data{};
    data.numSamples = 64;
    data.numInputs = 1;
    data.numOutputs = 1;
    data.inputs = &input;
    data.outputs = &output;
    data.inputParameterChanges = &changes;
    data.symbolicSampleSize = Vst::kSample32;

    REQUIRE(fixture.processor->process(data) == kResultOk);

    const auto tick = nlohmann::json::parse(fixture.processor->uiTickMessage());
    const auto& changed = tick["changed"];
    REQUIRE(changed.size() == 1);
    CHECK(changed[0]["id"] == "resonance");
    // The value crosses float -> JSON double, so compare with a tolerance.
    CHECK(std::fabs(changed[0]["normalized"].get<double>() - 0.4) < 1e-6);

    fixture.processor->setActive(false);
}

TEST_CASE("init message carries identity, parameters and meters", "[vst3][bridge]") {
    Fixture fixture;
    const auto init = nlohmann::json::parse(fixture.processor->uiInitMessage());

    CHECK(init["type"] == "init");
    CHECK(init["pluginId"].get<unsigned>() == opk::generated::kPluginUniqueId);
    CHECK(init["params"].size() == 4);
    CHECK(init["meters"].size() == 2);
    CHECK(init["params"][0]["id"] == "cutoff");
    CHECK(init["meters"][0]["id"] == "out.l");
}
