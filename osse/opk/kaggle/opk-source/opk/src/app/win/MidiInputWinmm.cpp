// Windows MIDI input backend for the OPK app host (WinMM).

#include "opk/app/midi_input.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace opk::app {
namespace {

std::string wideToUtf8(const wchar_t* text) {
    if (text == nullptr) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return {};
    std::string result(static_cast<std::size_t>(length - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), length, nullptr, nullptr);
    return result;
}

class WinmmMidiInput final : public MidiInput {
  public:
    ~WinmmMidiInput() override { close(); }

    std::vector<MidiInputInfo> devices() const override {
        std::vector<MidiInputInfo> result;
        const UINT count = midiInGetNumDevs();
        for (UINT index = 0; index < count; ++index) {
            MIDIINCAPSW caps{};
            if (midiInGetDevCapsW(index, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
            MidiInputInfo info;
            info.id = std::to_string(index);
            info.name = wideToUtf8(caps.szPname);
            info.isDefault = index == 0;
            result.push_back(std::move(info));
        }
        return result;
    }

    bool open(const std::string& deviceId, MidiInputCallback& callback,
              std::string* error) override {
        close();
        UINT index = 0;
        if (!deviceId.empty()) {
            try {
                index = static_cast<UINT>(std::stoul(deviceId));
            } catch (...) {
                index = 0;
            }
        }
        callback_ = &callback;
        const MMRESULT result =
            midiInOpen(&handle_, index,
                       reinterpret_cast<DWORD_PTR>(&WinmmMidiInput::midiCallback),
                       reinterpret_cast<DWORD_PTR>(this), CALLBACK_FUNCTION);
        if (result != MMSYSERR_NOERROR) {
            handle_ = nullptr;
            callback_ = nullptr;
            if (error != nullptr) *error = "cannot open the MIDI input device";
            return false;
        }
        return true;
    }

    void close() override {
        stop();
        if (handle_ != nullptr) {
            midiInClose(handle_);
            handle_ = nullptr;
        }
        callback_ = nullptr;
    }

    bool start() override {
        if (handle_ == nullptr || running_) return false;
        if (midiInStart(handle_) != MMSYSERR_NOERROR) return false;
        running_ = true;
        return true;
    }

    void stop() override {
        if (!running_) return;
        midiInStop(handle_);
        midiInReset(handle_); // flush queued callbacks before running_ clears
        running_ = false;
    }

  private:
    // Runs on the WinMM MIDI thread, never on the audio thread.
    static void CALLBACK midiCallback(HMIDIIN, UINT message, DWORD_PTR instance, DWORD_PTR param1,
                                      DWORD_PTR param2) {
        auto* self = reinterpret_cast<WinmmMidiInput*>(instance);
        if (self == nullptr || !self->running_ || self->callback_ == nullptr) return;
        if (message != MIM_DATA) return;

        const DWORD packed = static_cast<DWORD>(param1);
        std::uint8_t bytes[3] = {static_cast<std::uint8_t>(packed & 0xFF),
                                 static_cast<std::uint8_t>((packed >> 8) & 0xFF),
                                 static_cast<std::uint8_t>((packed >> 16) & 0xFF)};
        const std::uint8_t status = static_cast<std::uint8_t>(bytes[0] & 0xF0);
        const int length = (status == 0xC0 || status == 0xD0) ? 2 : 3;
        const std::int64_t timestampNanos =
            static_cast<std::int64_t>(static_cast<DWORD>(param2)) * 1000000;
        self->callback_->midiInputMessage(timestampNanos,
                                          std::span<const std::uint8_t>(bytes, length));
    }

    HMIDIIN handle_ = nullptr;
    MidiInputCallback* callback_ = nullptr;
    std::atomic<bool> running_{false};
};

} // namespace

std::unique_ptr<MidiInput> createMidiInput() {
    return std::make_unique<WinmmMidiInput>();
}

} // namespace opk::app

#endif // _WIN32
