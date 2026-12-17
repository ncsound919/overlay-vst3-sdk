// Integration tests for the OPK <-> VST3 bridge, with a mock host.
//
// Proves the live bridge without a DAW:
//   UI gesture -> beginEdit/performEdit/endEdit on the host
//   host automation (setParamNormalized and process queues) -> uiTickMessage
//   init message carries plugin identity, parameters and meters

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <vector>

#include <nlohmann/json.hpp>

// Must come before any other VST3-touching include (OpkParameter.h pulls in
// the SDK controller): it sets up the SDK's setState/getState workaround.
#include "OpkVst3Processor.h"

#include "HelloAnalog.h"
#include "opk/voice.h"
#include "opk_params.generated.h"
#include "OpkParameter.h"
#include "Vst3ParamId.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"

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

struct TestParamQueue final : public TestUnknown<Vst::IParamValueQueue> {    struct Point {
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

// In-memory IBStream for state/program round-trip tests.
struct TestStream final : public TestUnknown<IBStream> {
    std::vector<unsigned char> bytes;
    std::size_t position = 0;

    void rewind() { position = 0; }

    tresult PLUGIN_API read(void* buffer, int32 numBytes, int32* numBytesRead) override {
        const std::size_t available = bytes.size() - position;
        const std::size_t wanted =
            numBytes > 0 ? static_cast<std::size_t>(numBytes) : 0u;
        const std::size_t count = available < wanted ? available : wanted;
        if (count > 0) std::memcpy(buffer, bytes.data() + position, count);
        position += count;
        if (numBytesRead) *numBytesRead = static_cast<int32>(count);
        return kResultOk;
    }

    tresult PLUGIN_API write(void* buffer, int32 numBytes, int32* numBytesWritten) override {
        if (numBytes <= 0) {
            if (numBytesWritten) *numBytesWritten = 0;
            return kResultOk;
        }
        const auto count = static_cast<std::size_t>(numBytes);
        if (position + count > bytes.size()) bytes.resize(position + count);
        std::memcpy(bytes.data() + position, buffer, count);
        position += count;
        if (numBytesWritten) *numBytesWritten = numBytes;
        return kResultOk;
    }

    tresult PLUGIN_API seek(int64 pos, int32 mode, int64* result) override {
        std::int64_t next = pos;
        if (mode == kIBSeekCur) next = static_cast<std::int64_t>(position) + pos;
        else if (mode == kIBSeekEnd) next = static_cast<std::int64_t>(bytes.size()) + pos;
        if (next < 0) return kResultFalse;
        position = static_cast<std::size_t>(next);
        if (result) *result = next;
        return kResultOk;
    }

    tresult PLUGIN_API tell(int64* pos) override {
        if (pos) *pos = static_cast<int64>(position);
        return kResultOk;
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

// An instrument that records what the core voice manager decides for the
// events the VST3 adapter delivers.
struct MockInstrument final : opk::Plugin {
    static constexpr int kRecordCapacity = 64;

    const opk::PluginInfo& info() const noexcept override {
        static const opk::PluginInfo kInfo{"Mock Instrument", "OPK", "0.0.0", 0x12345678u, true};
        return kInfo;
    }

    opk::ParamRegistry& params() noexcept override { return params_; }
    opk::MeterRegistry& meters() noexcept override { return meters_; }

    void prepare(const opk::PrepareContext&) override { manager_.reset(); }
    void reset() override {
        manager_.reset();
        commandCount_ = 0;
    }

    void process(const opk::ProcessContext&, const opk::AudioBlock&,
                 std::span<const opk::Event> events) noexcept override {
        for (const opk::Event& event : events) {
            for (const opk::VoiceCommand& command : manager_.handle(event)) {
                if (commandCount_ < kRecordCapacity) {
                    commands_[static_cast<std::size_t>(commandCount_++)] = command;
                }
            }
        }
    }

    float paramValue(opk::ParamIndex) const noexcept override { return 0.0f; }

    std::span<const opk::VoiceCommand> commands() const noexcept {
        return {commands_.data(), static_cast<std::size_t>(commandCount_)};
    }

  private:
    opk::ParamRegistry params_;
    opk::MeterRegistry meters_;
    opk::VoiceManager<8> manager_;
    std::array<opk::VoiceCommand, kRecordCapacity> commands_{};
    int commandCount_ = 0;
};

struct TestEventList final : TestUnknown<Vst::IEventList> {
    std::vector<Vst::Event> events;

    int32 PLUGIN_API getEventCount() override { return static_cast<int32>(events.size()); }
    tresult PLUGIN_API getEvent(int32 index, Vst::Event& event) override {
        if (index < 0 || index >= static_cast<int32>(events.size())) return kResultFalse;
        event = events[static_cast<std::size_t>(index)];
        return kResultTrue;
    }
    tresult PLUGIN_API addEvent(Vst::Event& event) override {
        events.push_back(event);
        return kResultTrue;
    }
};

struct InstrumentFixture {
    std::unique_ptr<opk::vst3::OpkVst3Processor> processor;
    MockInstrument* instrument = nullptr;

    InstrumentFixture() {
        auto mock = std::make_unique<MockInstrument>();
        instrument = mock.get();
        processor = std::make_unique<opk::vst3::OpkVst3Processor>(std::move(mock));
        REQUIRE(processor->initialize(nullptr) == kResultOk);

        Vst::ProcessSetup setup{};
        setup.sampleRate = 48000.0;
        setup.maxSamplesPerBlock = 64;
        setup.symbolicSampleSize = Vst::kSample32;
        setup.processMode = Vst::kRealtime;
        REQUIRE(processor->setupProcessing(setup) == kResultOk);
        REQUIRE(processor->setActive(true) == kResultOk);
    }

    ~InstrumentFixture() { processor->terminate(); }

    void run(TestEventList& events, int numSamples = 64) {
        std::array<float, 64> outL{};
        std::array<float, 64> outR{};
        float* outChannels[2] = {outL.data(), outR.data()};

        Vst::AudioBusBuffers output{};
        output.numChannels = 2;
        output.channelBuffers32 = outChannels;

        Vst::ProcessData data{};
        data.numSamples = numSamples;
        data.numInputs = 0;
        data.numOutputs = 1;
        data.outputs = &output;
        data.inputEvents = &events;
        data.symbolicSampleSize = Vst::kSample32;
        REQUIRE(processor->process(data) == kResultOk);
    }
};

Vst::Event makeNoteEvent(bool on, int pitch, float velocity, int offset = 0) {
    Vst::Event event{};
    event.type = on ? Vst::Event::kNoteOnEvent : Vst::Event::kNoteOffEvent;
    event.sampleOffset = offset;
    if (on) {
        event.noteOn.pitch = static_cast<int16>(pitch);
        event.noteOn.velocity = velocity;
        event.noteOn.noteId = -1;
    } else {
        event.noteOff.pitch = static_cast<int16>(pitch);
        event.noteOff.velocity = velocity;
        event.noteOff.noteId = -1;
    }
    return event;
}

Vst::Event makeCcEvent(int number, int value, int offset = 0) {
    Vst::Event event{};
    event.type = Vst::Event::kLegacyMIDICCOutEvent;
    event.sampleOffset = offset;
    event.midiCCOut.channel = 0;
    event.midiCCOut.controlNumber = static_cast<uint8>(number);
    event.midiCCOut.value = static_cast<int8>(value);
    return event;
}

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

TEST_CASE("64-bit host buffers match the 32-bit engine path", "[vst3][process]") {
    constexpr int n = 32;
    float inL[n]{};
    float inR[n]{};
    for (int i = 0; i < n; ++i) {
        inL[i] = 0.25f * std::sin(0.1f * static_cast<float>(i));
        inR[i] = -0.2f * std::cos(0.07f * static_cast<float>(i));
    }

    auto render = [&](bool sample64, float* outL, float* outR) {
        Fixture fixture;

        Vst::ProcessSetup setup{};
        setup.sampleRate = 48000.0;
        setup.maxSamplesPerBlock = 64;
        setup.symbolicSampleSize = sample64 ? Vst::kSample64 : Vst::kSample32;
        setup.processMode = Vst::kRealtime;
        REQUIRE(fixture.processor->setupProcessing(setup) == kResultOk);
        REQUIRE(fixture.processor->canProcessSampleSize(sample64 ? Vst::kSample64 : Vst::kSample32) ==
                kResultTrue);
        REQUIRE(fixture.processor->setActive(true) == kResultOk);

        double inL64[n]{};
        double inR64[n]{};
        double outL64[n]{};
        double outR64[n]{};
        float outL32[n]{};
        float outR32[n]{};

        Vst::AudioBusBuffers input{};
        input.numChannels = 2;
        Vst::AudioBusBuffers output{};
        output.numChannels = 2;
        double* in64[2] = {inL64, inR64};
        double* out64[2] = {outL64, outR64};
        float* in32[2] = {inL, inR};
        float* out32[2] = {outL32, outR32};
        if (sample64) {
            for (int i = 0; i < n; ++i) {
                inL64[i] = inL[i];
                inR64[i] = inR[i];
            }
            input.channelBuffers64 = in64;
            output.channelBuffers64 = out64;
        } else {
            input.channelBuffers32 = in32;
            output.channelBuffers32 = out32;
        }

        Vst::ProcessData data{};
        data.numSamples = n;
        data.numInputs = 1;
        data.numOutputs = 1;
        data.inputs = &input;
        data.outputs = &output;
        data.symbolicSampleSize = sample64 ? Vst::kSample64 : Vst::kSample32;

        REQUIRE(fixture.processor->process(data) == kResultOk);
        for (int i = 0; i < n; ++i) {
            outL[i] = sample64 ? static_cast<float>(outL64[i]) : outL32[i];
            outR[i] = sample64 ? static_cast<float>(outR64[i]) : outR32[i];
        }
        fixture.processor->setActive(false);
    };

    float refL[n]{};
    float refR[n]{};
    float wideL[n]{};
    float wideR[n]{};
    render(false, refL, refR);
    render(true, wideL, wideR);
    // The double buffers only add a lossless widening: the engine result must
    // be the same as the native float path.
    for (int i = 0; i < n; ++i) {
        CHECK(std::fabs(refL[i] - wideL[i]) < 1e-6f);
        CHECK(std::fabs(refR[i] - wideR[i]) < 1e-6f);
    }
}

TEST_CASE("sidechain input bus reaches the plugin", "[vst3][process]") {
    constexpr int n = 64;
    float mainL[n]{};
    float mainR[n]{};
    float keyL[n]{};
    float keyR[n]{};
    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / 48000.0f;
        mainL[i] = 0.1f * std::sin(2.0f * 3.14159265f * 6000.0f * t);
        mainR[i] = mainL[i];
        keyL[i] = 0.8f * std::sin(2.0f * 3.14159265f * 1000.0f * t);
        keyR[i] = keyL[i];
    }

    auto run = [&](bool withSidechain, float* outL, float* outR) {
        Fixture fixture;

        Vst::ProcessSetup setup{};
        setup.sampleRate = 48000.0;
        setup.maxSamplesPerBlock = n;
        setup.symbolicSampleSize = Vst::kSample32;
        setup.processMode = Vst::kRealtime;
        REQUIRE(fixture.processor->setupProcessing(setup) == kResultOk);

        Vst::SpeakerArrangement inputArrangements[2] = {Vst::SpeakerArr::kStereo,
                                                       Vst::SpeakerArr::kStereo};
        Vst::SpeakerArrangement outputArrangements[1] = {Vst::SpeakerArr::kStereo};
        REQUIRE(fixture.processor->setBusArrangements(inputArrangements, 2,
                                                     outputArrangements, 1) == kResultOk);
        REQUIRE(fixture.processor->setActive(true) == kResultOk);

        float* mainChannels[2] = {mainL, mainR};
        float* keyChannels[2] = {keyL, keyR};
        float* outChannels[2] = {outL, outR};

        Vst::AudioBusBuffers inputs[2]{};
        inputs[0].numChannels = 2;
        inputs[0].channelBuffers32 = mainChannels;
        inputs[1].numChannels = withSidechain ? 2 : 0;
        inputs[1].channelBuffers32 = withSidechain ? keyChannels : nullptr;

        Vst::AudioBusBuffers outputs[1]{};
        outputs[0].numChannels = 2;
        outputs[0].channelBuffers32 = outChannels;

        Vst::ProcessData data{};
        data.numSamples = n;
        data.numInputs = 2;
        data.numOutputs = 1;
        data.inputs = inputs;
        data.outputs = outputs;
        data.symbolicSampleSize = Vst::kSample32;

        REQUIRE(fixture.processor->process(data) == kResultOk);
        fixture.processor->setActive(false);
    };

    float plainL[n]{};
    float plainR[n]{};
    float keyedL[n]{};
    float keyedR[n]{};
    run(false, plainL, plainR);
    run(true, keyedL, keyedR);

    bool differs = false;
    for (int i = 0; i < n; ++i) {
        CHECK(std::isfinite(keyedL[i]));
        CHECK(std::isfinite(keyedR[i]));
        if (std::fabs(keyedL[i] - plainL[i]) > 1e-7f) differs = true;
    }
    // The sidechain changed the render: the bus really reaches the plugin.
    CHECK(differs);
}

TEST_CASE("host sees the program list and program data", "[vst3][programs]") {
    Fixture fixture;
    REQUIRE(fixture.processor->getUnitCount() == 1);
    REQUIRE(fixture.processor->getProgramListCount() == 1);

    Vst::ProgramListInfo info{};
    REQUIRE(fixture.processor->getProgramListInfo(0, info) == kResultTrue);
    CHECK(info.programCount == 3);

    Vst::String128 name{};
    REQUIRE(fixture.processor->getProgramName(info.id, 1, name) == kResultTrue);
    char ascii[128]{};
    Steinberg::UString(name, 128).toAscii(ascii, static_cast<Steinberg::int32>(sizeof(ascii)));
    CHECK(std::string(ascii) == "Dark");

    // A host reads one program's chunk and loads it into another instance.
    const double cutoffBefore =
        fixture.processor->getParamNormalized(opk::vst3::vst3ParamId("cutoff"));
    TestStream chunk;
    REQUIRE(fixture.processor->getProgramData(info.id, 1, &chunk) == kResultOk);
    chunk.rewind();
    // Reading a program must not leave the live instance on that program.
    CHECK(fixture.processor->getParamNormalized(opk::vst3::vst3ParamId("cutoff")) ==
          cutoffBefore);

    Fixture second;
    REQUIRE(second.processor->setProgramData(info.id, 1, &chunk) == kResultOk);
    const double darkCutoff = (300.0 - 20.0) / (20000.0 - 20.0);
    CHECK(std::fabs(second.processor->getParamNormalized(opk::vst3::vst3ParamId("cutoff")) -
                    darkCutoff) < 1e-4);

    // The host-visible program selector drives the same programs and follows
    // program recall, so hosts that only expose kIsProgramChange see them.
    const Vst::ParamID programTag = opk::vst3::OpkVst3Processor::kProgramChangeTag;
    REQUIRE(fixture.processor->setParamNormalized(programTag, 1.0) == kResultOk);
    const double brightCutoff = (12000.0 - 20.0) / (20000.0 - 20.0);
    CHECK(std::fabs(fixture.processor->getParamNormalized(opk::vst3::vst3ParamId("cutoff")) -
                    brightCutoff) < 1e-4);
    CHECK(std::fabs(fixture.processor->getParamNormalized(programTag) - 1.0) < 1e-9);

    fixture.processor->uiAction("program.set", "1", false); // Dark
    CHECK(std::fabs(fixture.processor->getParamNormalized(programTag) - 0.5) < 1e-6);
}

TEST_CASE("program selection persists through the state chunk", "[vst3][programs]") {
    Fixture a;
    a.processor->uiAction("program.set", "2", false); // Bright
    const double brightCutoff = (12000.0 - 20.0) / (20000.0 - 20.0);
    CHECK(std::fabs(a.processor->getParamNormalized(opk::vst3::vst3ParamId("cutoff")) -
                    brightCutoff) < 1e-4);

    TestStream saved;
    REQUIRE(a.processor->getState(&saved) == kResultOk);
    saved.rewind();

    Fixture b;
    REQUIRE(b.processor->setState(&saved) == kResultOk);
    CHECK(std::fabs(b.processor->getParamNormalized(opk::vst3::vst3ParamId("cutoff")) -
                    brightCutoff) < 1e-4);
}

TEST_CASE("user preset files save and load", "[vst3][programs]") {
    Fixture fixture;
    const auto cutoff = opk::vst3::vst3ParamId("cutoff");
    const double initCutoff = (1800.0 - 20.0) / (20000.0 - 20.0);
    const double brightCutoff = (12000.0 - 20.0) / (20000.0 - 20.0);
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "opk-preset-roundtrip.opkpreset";

    fixture.processor->uiAction("program.set", "2", false); // Bright
    fixture.processor->uiAction("preset.save", path.string(), false);

    fixture.processor->uiAction("program.set", "0", false); // Init
    CHECK(std::fabs(fixture.processor->getParamNormalized(cutoff) - initCutoff) < 1e-4);

    fixture.processor->uiAction("preset.load", path.string(), false);
    CHECK(std::fabs(fixture.processor->getParamNormalized(cutoff) - brightCutoff) < 1e-4);

    // A preset from another plugin is refused: corrupt the unique id field
    // (magic 4 + version 2 + reserved 2 bytes).
    {
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        REQUIRE(file);
        const std::uint32_t wrongId = 0x12345678u;
        file.seekp(8);
        file.write(reinterpret_cast<const char*>(&wrongId), sizeof(wrongId));
    }
    fixture.processor->uiAction("program.set", "0", false);
    fixture.processor->uiAction("preset.load", path.string(), false);
    CHECK(std::fabs(fixture.processor->getParamNormalized(cutoff) - initCutoff) < 1e-4);

    std::filesystem::remove(path);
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

TEST_CASE("instrument note events reach the voice manager", "[vst3][events]") {
    InstrumentFixture fixture;
    TestEventList events;
    events.events.push_back(makeNoteEvent(true, 60, 0.8f, 0));
    events.events.push_back(makeNoteEvent(false, 60, 0.0f, 10));
    fixture.run(events);

    const auto commands = fixture.instrument->commands();
    REQUIRE(commands.size() == 2);
    CHECK(commands[0].type == opk::VoiceCommandType::Start);
    CHECK(commands[0].note == 60);
    CHECK(commands[0].sampleOffset == 0);
    CHECK(commands[1].type == opk::VoiceCommandType::Release);
    CHECK(commands[1].sampleOffset == 10);
}

TEST_CASE("a zero-velocity note-on is a note-off", "[vst3][events]") {
    InstrumentFixture fixture;
    TestEventList events;
    events.events.push_back(makeNoteEvent(true, 64, 0.9f, 0));
    events.events.push_back(makeNoteEvent(true, 64, 0.0f, 5));
    fixture.run(events);

    const auto commands = fixture.instrument->commands();
    REQUIRE(commands.size() == 2);
    CHECK(commands[0].type == opk::VoiceCommandType::Start);
    CHECK(commands[1].type == opk::VoiceCommandType::Release);
}

TEST_CASE("sustain CC holds a released note until the pedal lifts", "[vst3][events]") {
    InstrumentFixture fixture;
    TestEventList events;
    events.events.push_back(makeNoteEvent(true, 60, 0.8f));
    events.events.push_back(makeCcEvent(64, 127));
    events.events.push_back(makeNoteEvent(false, 60, 0.0f));
    events.events.push_back(makeCcEvent(64, 0));
    fixture.run(events);

    const auto commands = fixture.instrument->commands();
    REQUIRE(commands.size() == 2);
    CHECK(commands[0].type == opk::VoiceCommandType::Start);
    CHECK(commands[1].type == opk::VoiceCommandType::Release);
}

TEST_CASE("UI keyboard notes use the same event path", "[vst3][events]") {
    InstrumentFixture fixture;
    TestEventList events;
    fixture.processor->uiNoteOn(60, 0.7f);
    fixture.run(events);

    const auto commands = fixture.instrument->commands();
    REQUIRE(commands.size() == 1);
    CHECK(commands[0].type == opk::VoiceCommandType::Start);
    CHECK(commands[0].note == 60);
}

TEST_CASE("null host channel pointers become silence", "[vst3][process]") {
    // pluginval activates the sidechain bus with null channel buffers. The
    // adapter must hand the plugin a valid channel view, not a null pointer.
    Fixture fixture;

    Vst::ProcessSetup setup{};
    setup.sampleRate = 48000.0;
    setup.maxSamplesPerBlock = 64;
    setup.symbolicSampleSize = Vst::kSample32;
    setup.processMode = Vst::kRealtime;
    REQUIRE(fixture.processor->setupProcessing(setup) == kResultOk);

    Vst::SpeakerArrangement inputArrangements[2] = {Vst::SpeakerArr::kStereo,
                                                    Vst::SpeakerArr::kStereo};
    Vst::SpeakerArrangement outputArrangements[1] = {Vst::SpeakerArr::kStereo};
    REQUIRE(fixture.processor->setBusArrangements(inputArrangements, 2, outputArrangements, 1) ==
            kResultOk);
    REQUIRE(fixture.processor->setActive(true) == kResultOk);

    float mainL[64]{};
    float mainR[64]{};
    float outL[64]{};
    float* mainChannels[2] = {mainL, mainR};
    float* keyChannels[2] = {nullptr, nullptr};
    float* outChannels[2] = {outL, nullptr};

    Vst::AudioBusBuffers inputs[2]{};
    inputs[0].numChannels = 2;
    inputs[0].channelBuffers32 = mainChannels;
    inputs[1].numChannels = 2;
    inputs[1].channelBuffers32 = keyChannels;

    Vst::AudioBusBuffers outputs[1]{};
    outputs[0].numChannels = 2;
    outputs[0].channelBuffers32 = outChannels;

    Vst::ProcessData data{};
    data.numSamples = 64;
    data.numInputs = 2;
    data.numOutputs = 1;
    data.inputs = inputs;
    data.outputs = outputs;
    data.symbolicSampleSize = Vst::kSample32;

    REQUIRE(fixture.processor->process(data) == kResultOk);
    for (const float value : outL)
        CHECK(std::isfinite(value));
    fixture.processor->setActive(false);
}

TEST_CASE("parameter display text is null-terminated in the host buffer", "[vst3][params]") {
    opk::ParamInfo info;
    info.id = "cutoff";
    info.name = "Cutoff";
    info.unit = "Hz";
    info.min = 20.0f;
    info.max = 20000.0f;
    info.defaultValue = 1000.0f;

    opk::vst3::OpkParameter parameter(info, 1);
    Vst::String128 text{};
    for (int i = 0; i < 128; ++i)
        text[i] = static_cast<Vst::TChar>(0xABCD);

    parameter.toString(0.5, text);

    char expected[128] = {};
    info.formatValue(info.denormalise(0.5f), expected, sizeof(expected));

    int length = 0;
    while (length < 128 && text[length] != 0)
        ++length;
    REQUIRE(length < 127); // null right after the text, not only at 127
    for (int i = 0; i < length; ++i) {
        CHECK(text[i] == static_cast<Vst::TChar>(expected[i]));
    }
    CHECK(text[length + 1] == 0);
}
