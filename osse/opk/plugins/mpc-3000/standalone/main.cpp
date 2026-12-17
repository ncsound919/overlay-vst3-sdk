// MPC 3000 standalone application on OPK.
//
// The JUMPA-free OPK app layer provides what the JUCE standalone shell did:
// a WASAPI audio device, WinMM MIDI input, a native WebView2 window with the
// shared React UI, and a plugin host. This shell owns one Mpc3000Plugin
// instance and bridges it to those pieces:
//
//   MIDI thread --(SpscQueue)--> audio thread --> Mpc3000Plugin::process
//   UI thread  --(SpscQueue)--> audio thread
//   UI thread  <-- meters/param atomics -- audio thread
//
// Transport: Space toggles play/stop (a registered hotkey so it works while
// the WebView has focus); tempo starts at 120 BPM and the position advances
// while playing, exactly like a host's playhead.

#ifndef NOMINMAX
#define NOMINMAX // windows.h's min/max macros break the engine's std::min/std::clamp
#endif
#include <windows.h>
#include <combaseapi.h>
#include <commdlg.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "opk/app/app_window.h"
#include "opk/app/audio_device.h"
#include "opk/app/midi_input.h"
#include "opk/events.h"
#include "opk/plugin.h"
#include "opk/spsc_queue.h"

#include "Mpc3000Plugin.h"

namespace {

using opk::AudioBlock;
using opk::Event;
using opk::EventList;
using opk::EventType;
using opk::ParamIndex;
using opk::Plugin;
using opk::ProcessContext;
using opk::SpscQueue;

std::string toUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<std::size_t>(std::max(0, length)), '\0');
    if (length > 0)
        WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                            utf8.data(), length, nullptr, nullptr);
    return utf8;
}

std::string chooseImportFile(HWND owner) {
    wchar_t name[MAX_PATH] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFile = name;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter =
        L"MPC content (*.wav;*.snd;*.pgm;*.xpm;*.xpj;*.aps;*.all;*.akp;*.zip)\0"
        L"*.wav;*.snd;*.pgm;*.xpm;*.xpj;*.aps;*.all;*.akp;*.zip\0"
        L"All files (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return {};
    return toUtf8(name);
}

// Evidence hook for the standalone: WebView2 content is composited by DWM and
// cannot be captured with a screen grab in every session, so the bridge records
// that the page really connected, polled and sent gestures. UI thread only.
void logBridge(const std::string& line) {
    static const std::wstring path = [] {
        wchar_t temp[MAX_PATH] = L"";
        GetTempPathW(MAX_PATH, temp);
        return std::wstring(temp) + L"mpc-3000-standalone-bridge.log";
    }();
    std::ofstream(path, std::ios::app) << line << '\n';
}

// One MIDI stream parser with running status, so a device that sends split
// messages still produces complete events.
class MidiParser {
  public:
    template <typename Push>
    void feed(std::span<const std::uint8_t> bytes, Push&& push) {
        for (const std::uint8_t byte : bytes) {
            if (byte >= 0xF8) continue; // real-time bytes may interleave anywhere
            if ((byte & 0x80) != 0) {
                status_ = byte;
                haveData_ = 0;
                if ((byte & 0xF0) == 0xF0) { status_ = 0; haveData_ = 0; } // system: ignore
                continue;
            }
            if (status_ == 0) continue;
            data_[haveData_++] = byte;
            const int needed = ((status_ & 0xF0) == 0xC0 || (status_ & 0xF0) == 0xD0) ? 1 : 2;
            if (haveData_ < needed) continue;
            push(status_, data_[0], needed == 2 ? data_[1] : std::uint8_t{0});
            haveData_ = 0;
        }
    }

  private:
    std::uint8_t status_ = 0;
    int haveData_ = 0;
    std::array<std::uint8_t, 2> data_{};
};

void appendMidiAsEvent(SpscQueue<Event, 512>& queue, std::uint8_t status,
                       std::uint8_t data1, std::uint8_t data2) {
    Event event;
    const std::uint8_t kind = status & 0xF0;
    if (kind == 0x90 && data2 > 0) {
        event.type = EventType::NoteOn;
        event.note = static_cast<std::int16_t>(data1);
        event.value = static_cast<float>(data2) / 127.0f;
    } else if (kind == 0x80 || (kind == 0x90 && data2 == 0)) {
        event.type = EventType::NoteOff;
        event.note = static_cast<std::int16_t>(data1);
    } else {
        event.type = EventType::Midi;
        event.midi = {status, data1, data2};
    }
    queue.push(event); // drop on overflow: a lost note is better than blocking
}

class MidiBridge final : public opk::app::MidiInputCallback {
  public:
    explicit MidiBridge(SpscQueue<Event, 512>& queue) : queue_(queue) {}

    void midiInputMessage(std::int64_t, std::span<const std::uint8_t> bytes) noexcept override {
        parser_.feed(bytes, [this](std::uint8_t status, std::uint8_t data1, std::uint8_t data2) {
            appendMidiAsEvent(queue_, status, data1, data2);
        });
    }

  private:
    SpscQueue<Event, 512>& queue_;
    MidiParser parser_;
};

// UI <-> plugin bridge. Mirrors what the VST3 adapter's opk::UiHost does, minus
// the host parameter queue: the standalone owns the plugin directly.
class UiBridge final : public opk::UiHost {
  public:
    UiBridge(Plugin& plugin, SpscQueue<Event, 512>& uiEvents)
        : plugin_(plugin), uiEvents_(uiEvents) {}

    std::string uiInitMessage() const override {
        logBridge("init");
        const opk::ParamRegistry& registry = plugin_.params();
        nlohmann::json message;
        message["type"] = "init";
        message["pluginId"] = plugin_.info().uniqueId;
        message["stateVersion"] = 1;

        auto list = nlohmann::json::array();
        for (int i = 0; i < registry.size(); ++i) {
            const opk::ParamInfo& meta = registry.info(i);
            const float value = plugin_.paramValue(i);
            list.push_back({
                {"id", std::string(meta.id)},
                {"name", std::string(meta.name)},
                {"unit", std::string(meta.unit)},
                {"min", meta.min},
                {"max", meta.max},
                {"default", meta.defaultValue},
                {"value", value},
                {"normalized", registry.normalise(i, value)},
                {"skew", meta.skew},
            });
        }
        message["params"] = std::move(list);

        const opk::MeterRegistry& meters = plugin_.meters();
        auto meterList = nlohmann::json::array();
        for (int i = 0; i < meters.size(); ++i) {
            const opk::MeterInfo& meta = meters.info(i);
            meterList.push_back({
                {"id", std::string(meta.id)},
                {"name", std::string(meta.name)},
                {"unit", std::string(meta.unit)},
                {"min", meta.min},
                {"max", meta.max},
            });
        }
        message["meters"] = std::move(meterList);

        if (const std::string extra = plugin_.uiStateJson(); !extra.empty()) {
            auto parsed = nlohmann::json::parse(extra, nullptr, false);
            if (!parsed.is_discarded()) message["plugin"] = std::move(parsed);
        }
        return message.dump();
    }

    std::string uiTickMessage() override {
        static int ticks = 0;
        if (++ticks == 1 || ticks % 300 == 0) logBridge("tick " + std::to_string(ticks));
        if (!pendingMessage_.empty()) {
            std::string message = std::move(pendingMessage_);
            pendingMessage_.clear();
            return message;
        }

        const opk::MeterRegistry& meters = plugin_.meters();
        nlohmann::json message;
        message["type"] = "meters";
        auto values = nlohmann::json::object();
        for (int i = 0; i < meters.size(); ++i)
            values[std::string(meters.info(i).id)] = meters.value(i);
        message["values"] = std::move(values);

        auto changed = nlohmann::json::array();
        // MIDI-learned CC moves and other audio-thread parameter writes.
        if (auto* pluginChanges = plugin_.paramChanges()) {
            opk::ParamChange change;
            while (pluginChanges->pop(change)) {
                if (change.index >= 0 && change.index < plugin_.params().size()) {
                    dirty_[static_cast<std::size_t>(change.index) / 32].fetch_or(
                        1u << (static_cast<unsigned>(change.index) % 32), std::memory_order_relaxed);
                }
            }
        }
        for (std::size_t word = 0; word < dirty_.size(); ++word) {
            std::uint32_t bits = dirty_[word].exchange(0, std::memory_order_relaxed);
            while (bits != 0) {
                const unsigned bit = static_cast<unsigned>(std::countr_zero(bits));
                bits &= bits - 1;
                const ParamIndex index = static_cast<ParamIndex>(word * 32 + bit);
                if (index >= plugin_.params().size()) continue;
                const float value = plugin_.paramValue(index);
                changed.push_back({
                    {"id", std::string(plugin_.params().info(index).id)},
                    {"normalized", plugin_.params().normalise(index, value)},
                    {"value", value},
                });
            }
        }
        message["changed"] = std::move(changed);

        constexpr int kScopeFrames = 256;
        if (opk::Scope* scope = plugin_.scope()) {
            std::array<float, kScopeFrames * 2> frames{};
            const int count = scope->read(frames.data(), kScopeFrames);
            auto data = nlohmann::json::array();
            for (int i = 0; i < count * 2; ++i)
                data.push_back(std::round(frames[static_cast<std::size_t>(i)] * 1000.0f) / 1000.0f);
            message["scope"] = {{"frames", count}, {"data", std::move(data)}};
        }
        return message.dump();
    }

    void uiParamBegin(std::string_view) override {}

    void uiParamSet(std::string_view paramId, float normalizedValue) override {
        logBridge("param.set " + std::string(paramId) + " " + std::to_string(normalizedValue));
        const ParamIndex index = plugin_.params().find(paramId);
        if (index == opk::kInvalidParam) return;
        plugin_.paramChanged(index, plugin_.params().denormalise(index, normalizedValue));
        Event event;
        event.type = EventType::ParamValue;
        event.param = index;
        event.value = normalizedValue;
        uiEvents_.push(event);
    }

    void uiParamEnd(std::string_view) override {}

    void uiNoteOn(int note, float velocity) override {
        Event event;
        event.type = EventType::NoteOn;
        event.note = static_cast<std::int16_t>(note);
        event.value = velocity;
        uiEvents_.push(event);
    }

    void uiNoteOff(int note) override {
        Event event;
        event.type = EventType::NoteOff;
        event.note = static_cast<std::int16_t>(note);
        uiEvents_.push(event);
    }

    bool uiCustomProtocol() const override { return plugin_.uiUsesCustomProtocol(); }

    bool uiHandleRawMessage(std::string_view json) override {
        return plugin_.uiHandleRawMessage(json);
    }

    void uiPumpRawMessages(std::vector<std::string>& out) override {
        plugin_.uiPumpRawMessages(out);
    }

    void uiAction(std::string_view actionId, std::string_view payload, bool wantsFile) override {
        logBridge("action " + std::string(actionId));
        std::string actionPayload(payload);
        if (wantsFile) {
            actionPayload = chooseImportFile(GetActiveWindow());
            if (actionPayload.empty()) return; // cancelled
        }
        const std::string state = plugin_.uiAction(actionId, actionPayload);
        markAllChanged();
        if (state.empty()) return;

        nlohmann::json message;
        message["type"] = "plugin.state";
        auto parsed = nlohmann::json::parse(state, nullptr, false);
        message["data"] = parsed.is_discarded() ? nlohmann::json(state) : std::move(parsed);
        pendingMessage_ = message.dump();
    }

  private:
    void markAllChanged() {
        for (int i = 0; i < plugin_.params().size(); ++i)
            dirty_[static_cast<std::size_t>(i) / 32].fetch_or(
                1u << (static_cast<unsigned>(i) % 32), std::memory_order_relaxed);
    }

    Plugin& plugin_;
    SpscQueue<Event, 512>& uiEvents_;
    std::string pendingMessage_;
    std::array<std::atomic<std::uint32_t>, (opk::kMaxParams + 31) / 32> dirty_{};
};

class AudioEngine final : public opk::app::AudioDeviceCallback {
  public:
    AudioEngine(Plugin& plugin, SpscQueue<Event, 512>& uiEvents, SpscQueue<Event, 512>& midiEvents)
        : plugin_(plugin), uiEvents_(uiEvents), midiEvents_(midiEvents) {}

    void audioDevicePrepare(int sampleRate, int blockSize) override {
        sampleRate_ = sampleRate > 0 ? sampleRate : 48000;
        blockSize_ = std::max(1, blockSize);
        logBridge("audio " + std::to_string(sampleRate_) + " Hz x " + std::to_string(blockSize_));
        plugin_.prepare({static_cast<double>(sampleRate_), blockSize_});
    }

    void audioDeviceProcess(std::span<float* const>, std::span<float* const> outputs,
                            int numFrames) noexcept override {
        EventList events;
        Event event;
        while (events.size() < EventList::kMaxEvents && uiEvents_.pop(event)) events.add(event);
        while (events.size() < EventList::kMaxEvents && midiEvents_.pop(event)) events.add(event);
        events.sortBySampleOffset();

        ProcessContext context;
        context.sampleRate = static_cast<double>(sampleRate_);
        context.maxBlockSize = blockSize_;
        context.samplePosition = samplePosition_;
        context.transport.playing = playing_.load(std::memory_order_relaxed);
        context.transport.bpm = tempo_.load(std::memory_order_relaxed);
        context.transport.ppqPosition = ppqPosition_;

        AudioBlock audio{outputs.data(), static_cast<int>(outputs.size()), numFrames};
        plugin_.process(context, audio, events.view());

        samplePosition_ += numFrames;
        if (context.transport.playing)
            ppqPosition_ += static_cast<double>(numFrames) * context.transport.bpm / 60.0
                            / context.sampleRate;
    }

    void audioDeviceRelease() override {}

    void togglePlay() { playing_.store(!playing_.load(std::memory_order_relaxed)); }
    bool playing() const { return playing_.load(std::memory_order_relaxed); }

  private:
    Plugin& plugin_;
    SpscQueue<Event, 512>& uiEvents_;
    SpscQueue<Event, 512>& midiEvents_;
    int sampleRate_ = 48000;
    int blockSize_ = 512;
    std::int64_t samplePosition_ = 0;
    double ppqPosition_ = 0.0;
    std::atomic<bool> playing_{false};
    std::atomic<double> tempo_{120.0};
};

int run() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    auto plugin = std::make_unique<opk::plugins::Mpc3000Plugin>();
    SpscQueue<Event, 512> uiEvents;
    SpscQueue<Event, 512> midiEvents;

    UiBridge uiBridge(*plugin, uiEvents);
    AudioEngine engine(*plugin, uiEvents, midiEvents);
    MidiBridge midiBridge(midiEvents);

    std::string error;
    auto audioDevice = opk::app::createAudioDevice();
    if (audioDevice == nullptr) {
        MessageBoxW(nullptr, L"The OPK audio device backend is not available.", L"MPC 3000", MB_ICONERROR);
        return 1;
    }
    opk::app::AudioDeviceConfig audioConfig;
    audioConfig.sampleRate = 48000;
    audioConfig.blockSize = 512;
    audioConfig.inputChannels = 0;
    audioConfig.outputChannels = 2;
    if (!audioDevice->open(audioConfig, engine, &error)) {
        MessageBoxW(nullptr, (L"Could not open an audio output: " + std::wstring(error.begin(), error.end())).c_str(),
                    L"MPC 3000", MB_ICONERROR);
        return 1;
    }

    auto midiInput = opk::app::createMidiInput();
    if (midiInput != nullptr) {
        const auto devices = midiInput->devices();
        if (!devices.empty()) {
            const auto it = std::find_if(devices.begin(), devices.end(),
                                        [](const opk::app::MidiInputInfo& info) { return info.isDefault; });
            const std::string deviceId = it != devices.end() ? it->id : devices.front().id;
            midiInput->open(deviceId, midiBridge, &error);
            midiInput->start();
        }
    }

    auto window = opk::app::createAppWindow();
    if (window == nullptr) {
        MessageBoxW(nullptr, L"The OPK app window backend is not available.", L"MPC 3000", MB_ICONERROR);
        return 1;
    }
    opk::app::AppWindowConfig windowConfig;
    windowConfig.title = "MPC 3000";
    windowConfig.width = 1280;
    windowConfig.height = 800;
    if (!window->open(windowConfig, uiBridge, &error)) {
        MessageBoxW(nullptr, (L"Could not open the editor window: " + std::wstring(error.begin(), error.end())).c_str(),
                    L"MPC 3000", MB_ICONERROR);
        return 1;
    }

    if (!audioDevice->start()) {
        MessageBoxW(nullptr, L"The audio device did not start.", L"MPC 3000", MB_ICONERROR);
        window->close();
        return 1;
    }

    RegisterHotKey(nullptr, 1, 0, VK_SPACE); // Space = play/stop while the WebView has focus

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_HOTKEY && message.wParam == 1) engine.togglePlay();
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    UnregisterHotKey(nullptr, 1);
    audioDevice->stop();
    audioDevice->close();
    if (midiInput != nullptr) {
        midiInput->stop();
        midiInput->close();
    }
    window->close();
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    return run();
}
