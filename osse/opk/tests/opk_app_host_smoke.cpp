// Smoke tests for the real Windows app backends. They need audio hardware; on
// a machine without it they skip instead of failing.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <span>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "opk/app/audio_device.h"
#include "opk/app/midi_input.h"
#include "opk/app/plugin_host.h"
#include "opk/events.h"
#include "opk/process.h"

namespace {

using namespace opk;
using namespace opk::app;

struct SilentSink final : AudioDeviceCallback {
    void audioDevicePrepare(int sampleRateIn, int blockSizeIn) override {
        sampleRate = sampleRateIn;
        blockSize = blockSizeIn;
        prepared = true;
    }

    void audioDeviceProcess(std::span<float* const>, std::span<float* const> outputs,
                            int numFrames) noexcept override {
        ++calls;
        for (float* channel : outputs) {
            if (channel != nullptr) std::fill_n(channel, numFrames, 0.0f);
        }
    }

    void audioDeviceRelease() override { released = true; }

    std::atomic<int> calls{0};
    int sampleRate = 0;
    int blockSize = 0;
    bool prepared = false;
    bool released = false;
};

} // namespace

TEST_CASE("app host: audio device enumerates", "[app][host]") {
    auto device = createAudioDevice();
    REQUIRE(device);
    const auto outputs = device->devices(false);
    for (const auto& info : outputs) {
        INFO(info.name);
        CHECK_FALSE(info.id.empty());
    }
}

TEST_CASE("app host: renders silence on the default output", "[app][host]") {
    auto device = createAudioDevice();
    REQUIRE(device);
    const auto outputs = device->devices(false);
    if (outputs.empty()) return; // headless machine: nothing to open

    SilentSink sink;
    AudioDeviceConfig config;
    config.outputChannels = 2;
    config.inputChannels = 0;
    std::string error;
    const bool opened = device->open(config, sink, &error);
    INFO(error);
    REQUIRE(opened);
    CHECK(sink.prepared);
    CHECK(sink.sampleRate > 0);
    CHECK(sink.blockSize > 0);

    REQUIRE(device->start());
    CHECK(device->running());
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    device->stop();
    CHECK_FALSE(device->running());
    CHECK(sink.calls.load() > 0);

    device->close();
    CHECK(sink.released);
}

TEST_CASE("app host: midi input enumerates", "[app][host]") {
    auto midi = createMidiInput();
    REQUIRE(midi);
    const auto inputs = midi->devices();
    for (const auto& info : inputs) {
        INFO(info.name);
        CHECK_FALSE(info.id.empty());
    }
}

TEST_CASE("app host: scans, runs and round-trips a VST3", "[app][host][vst3]") {
    auto host = createPluginHost();
    REQUIRE(host);
    REQUIRE(std::filesystem::exists(OPK_TEST_VST3_PLUGIN));

    const auto scan = host->scan({OPK_TEST_VST3_PLUGIN});
    for (const auto& failure : scan.failedModules) INFO(failure);
    REQUIRE(scan.plugins.size() == 1);
    const auto& descriptor = scan.plugins.front();
    CHECK_FALSE(descriptor.name.empty());
    CHECK_FALSE(descriptor.classId.empty());
    CHECK(descriptor.format == PluginFormat::Vst3);

    std::string error;
    auto plugin = host->create(descriptor, &error);
    INFO(descriptor.name);
    REQUIRE(plugin);
    const bool prepared = plugin->prepare(48000.0, 256, 2, 2, &error);
    INFO(error);
    REQUIRE(prepared);

    float left[256]{};
    float right[256]{};
    float* channels[2] = {left, right};
    AudioBlock block{channels, 2, 256};
    ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = 256;

    EventList events;
    Event noteOn;
    noteOn.type = EventType::NoteOn;
    noteOn.note = 60;
    noteOn.value = 0.8f;
    events.add(noteOn);
    plugin->process(context, block, events.view());

    std::vector<std::uint8_t> state;
    const bool saved = plugin->saveState(&state, &error);
    INFO(error);
    REQUIRE(saved);
    CHECK(state.size() >= 16);
    REQUIRE(plugin->loadState(state, &error));
    plugin->release();
}
