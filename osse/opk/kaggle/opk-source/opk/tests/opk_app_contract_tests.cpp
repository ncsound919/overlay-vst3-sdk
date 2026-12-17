// Contract tests for the opk::app host interfaces. The fakes model the
// behaviour the platform backends must provide, so a backend can be checked
// against the same expectations.

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "opk/app/app_window.h"
#include "opk/app/audio_device.h"
#include "opk/app/midi_input.h"
#include "opk/app/plugin_host.h"
#include "opk/app/settings_store.h"
#include "opk/app/transport.h"

namespace {

using namespace opk;
using namespace opk::app;

// --- audio device ---------------------------------------------------------

class FakeAudioDevice final : public AudioDevice {
  public:
    std::vector<AudioDeviceInfo> devices(bool forInput) const override {
        AudioDeviceInfo info;
        info.id = forInput ? "in-0" : "out-0";
        info.name = "Fake";
        info.maxInputChannels = forInput ? 2 : 0;
        info.maxOutputChannels = forInput ? 0 : 2;
        info.isDefault = true;
        return {info};
    }

    bool open(const AudioDeviceConfig& config, AudioDeviceCallback& callback,
              std::string* error) override {
        if (openFails) {
            if (error) *error = "fake open failure";
            return false;
        }
        callback_ = &callback;
        config_ = config;
        config_.sampleRate = negotiatedSampleRate;
        config_.blockSize = negotiatedBlockSize;
        callback.audioDevicePrepare(config_.sampleRate, config_.blockSize);
        prepared_ = true;
        return true;
    }

    void close() override {
        if (prepared_) {
            callback_->audioDeviceRelease();
            prepared_ = false;
        }
        callback_ = nullptr;
        running_ = false;
    }

    bool start() override {
        if (callback_ == nullptr || running_) return false;
        running_ = true;
        return true;
    }

    void stop() override { running_ = false; }

    const AudioDeviceConfig& config() const noexcept override { return config_; }
    bool running() const noexcept override { return running_; }

    // Test driver: what the platform backend does when the OS hands it a block.
    void render(std::span<float* const> inputs, std::span<float* const> outputs, int frames) {
        if (running_ && callback_) callback_->audioDeviceProcess(inputs, outputs, frames);
    }

    bool openFails = false;
    int negotiatedSampleRate = 48000;
    int negotiatedBlockSize = 128;

  private:
    AudioDeviceConfig config_{};
    AudioDeviceCallback* callback_ = nullptr;
    bool prepared_ = false;
    bool running_ = false;
};

struct AudioSink final : AudioDeviceCallback {
    void audioDevicePrepare(int sampleRateIn, int blockSizeIn) override {
        sampleRate = sampleRateIn;
        blockSize = blockSizeIn;
    }
    void audioDeviceProcess(std::span<float* const>, std::span<float* const> outputs,
                            int numFrames) noexcept override {
        renderedFrames.push_back(numFrames);
        if (!outputs.empty() && outputs[0] != nullptr && numFrames > 0) outputs[0][0] = 0.5f;
    }
    void audioDeviceRelease() override { released = true; }

    int sampleRate = 0;
    int blockSize = 0;
    bool released = false;
    std::vector<int> renderedFrames;
};

TEST_CASE("app: audio device open negotiates and prepares", "[app][contract]") {
    FakeAudioDevice device;
    AudioSink sink;
    device.negotiatedSampleRate = 44100;
    device.negotiatedBlockSize = 64;

    AudioDeviceConfig requested;
    requested.sampleRate = 48000;
    requested.blockSize = 256;
    requested.outputChannels = 2;

    std::string error;
    REQUIRE(device.open(requested, sink, &error));
    CHECK(sink.sampleRate == 44100);
    CHECK(sink.blockSize == 64);
    CHECK(device.config().sampleRate == 44100);
    CHECK(device.config().blockSize == 64);

    REQUIRE(device.start());
    CHECK(device.running());

    float left[16]{};
    float right[16]{};
    float* outputs[2] = {left, right};
    device.render({}, std::span<float* const>(outputs, 2), 16);
    REQUIRE(sink.renderedFrames.size() == 1);
    CHECK(sink.renderedFrames[0] == 16);
    CHECK(left[0] == 0.5f);

    device.stop();
    CHECK_FALSE(device.running());
    device.render({}, std::span<float* const>(outputs, 2), 16);
    CHECK(sink.renderedFrames.size() == 1); // no callback while stopped

    device.close();
    CHECK(sink.released);
}

TEST_CASE("app: audio device reports open failures", "[app][contract]") {
    FakeAudioDevice device;
    device.openFails = true;
    AudioSink sink;
    std::string error;

    CHECK_FALSE(device.open({}, sink, &error));
    CHECK(error == "fake open failure");
    CHECK_FALSE(device.running());
    CHECK_FALSE(device.start());
}

// --- MIDI input -----------------------------------------------------------

class FakeMidiInput final : public MidiInput {
  public:
    std::vector<MidiInputInfo> devices() const override {
        return {MidiInputInfo{"m0", "Fake MIDI", true}};
    }

    bool open(const std::string& deviceId, MidiInputCallback& callback,
              std::string* error) override {
        if (openFails) {
            if (error) *error = "fake midi open failure";
            return false;
        }
        deviceId_ = deviceId;
        callback_ = &callback;
        return true;
    }

    void close() override {
        callback_ = nullptr;
        running_ = false;
    }

    bool start() override {
        if (callback_ == nullptr) return false;
        running_ = true;
        return true;
    }

    void stop() override { running_ = false; }

    // Test driver: what the backend does when a MIDI message arrives.
    void emit(std::int64_t timestampNanos, std::span<const std::uint8_t> bytes) {
        if (running_ && callback_) callback_->midiInputMessage(timestampNanos, bytes);
    }

    bool openFails = false;
    std::string deviceId_;

  private:
    MidiInputCallback* callback_ = nullptr;
    bool running_ = false;
};

struct MidiSink final : MidiInputCallback {
    void midiInputMessage(std::int64_t timestampNanos,
                          std::span<const std::uint8_t> bytes) noexcept override {
        timestamp = timestampNanos;
        last.assign(bytes.begin(), bytes.end());
    }

    std::int64_t timestamp = -1;
    std::vector<std::uint8_t> last;
};

TEST_CASE("app: midi input delivers only while started", "[app][contract]") {
    FakeMidiInput midi;
    MidiSink sink;
    const std::uint8_t noteOn[3] = {0x90, 60, 100};

    midi.emit(1, std::span<const std::uint8_t>(noteOn));
    CHECK(sink.last.empty()); // not open/started yet

    std::string error;
    REQUIRE(midi.open("m0", sink, &error));
    CHECK(midi.deviceId_ == "m0");
    REQUIRE(midi.start());

    midi.emit(42, std::span<const std::uint8_t>(noteOn));
    CHECK(sink.timestamp == 42);
    CHECK(sink.last == std::vector<std::uint8_t>{0x90, 60, 100});

    midi.stop();
    midi.emit(43, std::span<const std::uint8_t>(noteOn));
    CHECK(sink.timestamp == 42); // stopped: no delivery
    midi.close();
}

// --- settings -------------------------------------------------------------

class FakeSettingsStore final : public SettingsStore {
  public:
    std::optional<std::string> get(std::string_view key) const override {
        const auto it = values.find(std::string(key));
        if (it == values.end()) return std::nullopt;
        return it->second;
    }

    void set(std::string_view key, std::string value) override {
        values[std::string(key)] = std::move(value);
    }

    void remove(std::string_view key) override { values.erase(std::string(key)); }

    bool load(std::string* error) override {
        if (loadFails) {
            if (error) *error = "fake load failure";
            return false;
        }
        values = persisted;
        return true;
    }

    bool save(std::string* error) const override {
        if (saveFails) {
            if (error) *error = "fake save failure";
            return false;
        }
        persisted = values;
        return true;
    }

    bool loadFails = false;
    bool saveFails = false;
    std::map<std::string, std::string> values;
    mutable std::map<std::string, std::string> persisted;
};

TEST_CASE("app: settings round-trip and failures", "[app][contract]") {
    FakeSettingsStore settings;
    std::string error;

    CHECK_FALSE(settings.get("theme").has_value());
    settings.set("theme", "dark");
    settings.set("layout", "wide");
    REQUIRE(settings.get("theme").has_value());
    CHECK(*settings.get("theme") == "dark");

    settings.remove("layout");
    CHECK_FALSE(settings.get("layout").has_value());

    REQUIRE(settings.save(&error));
    settings.values.clear();
    REQUIRE(settings.load(&error));
    CHECK(*settings.get("theme") == "dark");

    settings.saveFails = true;
    CHECK_FALSE(settings.save(&error));
    CHECK(error == "fake save failure");

    settings.loadFails = true;
    CHECK_FALSE(settings.load(&error));
    CHECK(error == "fake load failure");
}

// --- plugin host ----------------------------------------------------------

class FakeHostedPlugin final : public HostedPlugin {
  public:
    explicit FakeHostedPlugin(PluginDescriptor descriptor) : descriptor_(std::move(descriptor)) {}

    const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }

    bool prepare(double sampleRateIn, int maxBlockSizeIn, int inputChannels,
                 int outputChannelsIn, std::string* error) override {
        if (prepareFails) {
            if (error) *error = "fake prepare failure";
            return false;
        }
        prepared = true;
        sampleRate = sampleRateIn;
        maxBlockSize = maxBlockSizeIn;
        inputs = inputChannels;
        outputs = outputChannelsIn;
        return true;
    }

    void release() override { prepared = false; }

    void process(const ProcessContext&, AudioBlock& audio,
                 std::span<const Event> events) noexcept override {
        ++processCalls;
        lastEvents = static_cast<int>(events.size());
        if (audio.channels != nullptr && audio.numFrames > 0) audio.channels[0][0] += 1.0f;
    }

    bool saveState(std::vector<std::uint8_t>* state, std::string*) const override {
        *state = state_;
        return true;
    }

    bool loadState(std::span<const std::uint8_t> state, std::string*) override {
        state_.assign(state.begin(), state.end());
        return true;
    }

    bool prepareFails = false;
    bool prepared = false;
    double sampleRate = 0.0;
    int maxBlockSize = 0;
    int inputs = 0;
    int outputs = 0;
    int processCalls = 0;
    int lastEvents = 0;

  private:
    PluginDescriptor descriptor_;
    std::vector<std::uint8_t> state_;
};

class FakePluginHost final : public PluginHost {
  public:
    PluginScanResult scan(const std::vector<std::string>& modulePaths) override {
        scannedPaths = modulePaths;
        PluginDescriptor descriptor;
        descriptor.format = PluginFormat::Vst3;
        descriptor.modulePath = modulePaths.empty() ? std::string{} : modulePaths.front();
        descriptor.classId = "class-1";
        descriptor.name = "Fake Plug";
        descriptor.manufacturer = "Fake Co";
        descriptor.version = "1.0.0";
        descriptor.isInstrument = false;

        PluginScanResult result;
        result.plugins.push_back(std::move(descriptor));
        result.failedModules.push_back("bad.vst3");
        return result;
    }

    std::unique_ptr<HostedPlugin> create(const PluginDescriptor& descriptor,
                                         std::string* error) override {
        if (createFails) {
            if (error) *error = "fake create failure";
            return nullptr;
        }
        return std::make_unique<FakeHostedPlugin>(descriptor);
    }

    bool createFails = false;
    std::vector<std::string> scannedPaths;
};

TEST_CASE("app: plugin host scan, create, process and state", "[app][contract]") {
    FakePluginHost host;
    const auto scan = host.scan({"C:/plugins/Fake.vst3"});
    REQUIRE(scan.plugins.size() == 1);
    CHECK(scan.plugins[0].modulePath == "C:/plugins/Fake.vst3");
    CHECK(scan.plugins[0].classId == "class-1");
    CHECK(scan.failedModules.size() == 1);

    std::string error;
    auto plugin = host.create(scan.plugins[0], &error);
    REQUIRE(plugin);
    auto* fake = dynamic_cast<FakeHostedPlugin*>(plugin.get());
    REQUIRE(fake != nullptr);
    CHECK(plugin->descriptor().name == "Fake Plug");
    REQUIRE(plugin->prepare(48000.0, 256, 2, 2, &error));

    ProcessContext context;
    context.sampleRate = 48000.0;
    context.maxBlockSize = 256;
    float left[32]{};
    float right[32]{};
    float* channels[2] = {left, right};
    AudioBlock block{channels, 2, 32};
    EventList events;
    events.add(Event{});
    plugin->process(context, block, events.view());
    CHECK(left[0] == 1.0f);
    CHECK(fake->lastEvents == 1);

    std::vector<std::uint8_t> saved;
    REQUIRE(plugin->saveState(&saved, &error));
    CHECK(saved.empty());
    REQUIRE(plugin->loadState(std::span<const std::uint8_t>{}, &error));
    plugin->release();

    host.createFails = true;
    CHECK_FALSE(host.create(scan.plugins[0], &error));
    CHECK(error == "fake create failure");
}

// --- app window -----------------------------------------------------------

class FakeUiHost final : public UiHost {
  public:
    std::string uiInitMessage() const override { return "{\"ready\":true}"; }
    std::string uiTickMessage() override {
        ++ticks;
        return "{}";
    }
    void uiParamBegin(std::string_view paramId) override { began.emplace_back(paramId); }
    void uiParamSet(std::string_view, float normalizedValue) override { lastValue = normalizedValue; }
    void uiParamEnd(std::string_view) override {}
    void uiNoteOn(int note, float velocityIn) override {
        noteOn = note;
        velocity = velocityIn;
    }
    void uiNoteOff(int note) override { noteOff = note; }
    void uiAction(std::string_view actionId, std::string_view payload, bool wantsFile) override {
        action = std::string(actionId);
        actionPayload = std::string(payload);
        fileRequested = wantsFile;
    }

    int ticks = 0;
    std::vector<std::string> began;
    float lastValue = 0.0f;
    int noteOn = -1;
    int noteOff = -1;
    float velocity = 0.0f;
    std::string action;
    std::string actionPayload;
    bool fileRequested = false;
};

class FakeAppWindow final : public AppWindow {
  public:
    bool open(const AppWindowConfig& config, UiHost& uiHost, std::string*) override {
        config_ = config;
        uiHost_ = &uiHost;
        open_ = true;
        return true;
    }
    void close() override { open_ = false; }
    bool isOpen() const noexcept override { return open_; }

    AppWindowConfig config_;
    UiHost* uiHost_ = nullptr;

  private:
    bool open_ = false;
};

TEST_CASE("app: window exposes the same UiHost contract as plugins", "[app][contract]") {
    FakeAppWindow window;
    FakeUiHost ui;
    AppWindowConfig config;
    config.title = "Test App";
    config.width = 800;

    std::string error;
    REQUIRE(window.open(config, ui, &error));
    CHECK(window.isOpen());
    CHECK(window.config_.title == "Test App");
    CHECK(window.uiHost_ == &ui);

    CHECK(ui.uiInitMessage() == "{\"ready\":true}");
    ui.uiTickMessage();
    CHECK(ui.ticks == 1);

    ui.uiParamBegin("gain");
    ui.uiParamSet("gain", 0.75f);
    REQUIRE(ui.began.size() == 1);
    CHECK(ui.began[0] == "gain");
    CHECK(ui.lastValue == 0.75f);

    ui.uiNoteOn(60, 0.5f);
    ui.uiNoteOff(60);
    CHECK(ui.noteOn == 60);
    CHECK(ui.noteOff == 60);
    CHECK(ui.velocity == 0.5f);

    ui.uiAction("load", "C:/x.wav", true);
    CHECK(ui.action == "load");
    CHECK(ui.actionPayload == "C:/x.wav");
    CHECK(ui.fileRequested);

    window.close();
    CHECK_FALSE(window.isOpen());
}

TEST_CASE("app: transport snapshot defaults", "[app][contract]") {
    HostTransport transport;
    CHECK(transport.playing == false);
    CHECK(transport.bpm == 120.0);
    CHECK(transport.timeSigNumerator == 4);
    CHECK(transport.samplePosition == 0);
}

} // namespace
