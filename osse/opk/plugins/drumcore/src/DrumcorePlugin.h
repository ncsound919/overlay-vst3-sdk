#pragma once

// DrumCore on OPK.
//
// Ported from the JUCE plugin `DrumCore`
// (`E:\VST PLUGINS\DrumCore\source\plugin`): a six-voice drum instrument that
// plays the factory presets through a pre-rendered velocity-layer bank, a
// fixed 48-slot pool, a hat choke and a saturating drum bus.
//
// The realtime player is the JUCE-free `drumcore/DrumKitEngine.h`; the
// underlying DSP (voice renderers, patch model, factory presets) is the
// original JUCE-free core copied verbatim under `src/drumcore`. This header is
// the `opk::Plugin` shell: parameter registry, MIDI/event dispatch, meters,
// scope and state.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"
#include "drumcore/DrumKitEngine.h"

namespace opk::plugins {

class DrumcorePlugin final : public Plugin {
  public:
    // params.json order (codegen emits the same order). Permanent.
    enum Param : int {
        kPreset = 0,
        kMaster,
        kLevelKick,
        kLevelSnare,
        kLevelClap,
        kLevelHat,
        kLevelHatOpen,
        kLevelTom,
        kNumParams,
    };

    static constexpr int kNumVoices = drumcore::DrumKit::kNumVoices;

    DrumcorePlugin() noexcept {
        static_assert(opk::generated::kDrumcoreParams.size() ==
                          static_cast<std::size_t>(kNumParams),
                      "params.json and the Param enum are out of sync");
        opk::generated::registerDrumcoreParams(params_);
        opk::generated::registerDrumcoreMeters(meters_);
        meterOutL_ = meters_.find("out.l");
        meterOutR_ = meters_.find("out.r");
        meterVoices_ = meters_.find("voices");

        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        engine_.selectPreset(presetIndex());
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName,
                                      opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId,
                                      true};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    // Tests and message-thread pad configuration reach the player directly.
    drumcore::DrumKit& engine() noexcept { return engine_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        engine_.prepare(sampleRate_);
        engine_.selectPreset(presetIndex());
        engine_.ensurePresetRendered(presetIndex());
        reset();
    }

    void reset() override {
        engine_.reset();
        uiPeakL_ = 0.0f;
        uiPeakR_ = 0.0f;
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    int latencySamples() const override { return 0; }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const int frames = audio.numFrames;
        if (frames <= 0) return;

        for (int channel = 0; channel < audio.numChannels; ++channel) {
            if (audio.channels[channel] != nullptr)
                std::fill_n(audio.channels[channel], frames, 0.0f);
        }

        float* left = audio.channels[0];
        if (left == nullptr) return;
        float* right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        engine_.beginBlock();

        // Pad triggers queued by the surface buttons.
        const std::uint32_t pads = padRequests_.exchange(0, std::memory_order_acquire);
        for (int voice = 0; voice < kNumVoices; ++voice) {
            if ((pads & (1u << static_cast<unsigned>(voice))) != 0u) {
                engine_.noteOn(voice, 0.9f, levelDb(voice));
            }
        }

        int position = 0;
        for (const Event& event : events) {
            const int at = std::clamp(event.sampleOffset, 0, frames);
            if (at > position) {
                engine_.render(left, right, position, at - position);
                position = at;
            }
            handleEvent(event);
        }
        if (position < frames) engine_.render(left, right, position, frames - position);

        engine_.processBus(left, right, frames, masterDb());

        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
            peakL = std::max(peakL, std::fabs(left[i]));
            if (right != nullptr) peakR = std::max(peakR, std::fabs(right[i]));
            scope_.write(left[i], right != nullptr ? right[i] : left[i]);
        }
        if (right == nullptr) peakR = peakL;

        uiPeakL_ = std::max(peakL, uiPeakL_ * 0.996f);
        uiPeakR_ = std::max(peakR, uiPeakR_ * 0.996f);
        meters_.setValue(meterOutL_, gainToDb(uiPeakL_));
        meters_.setValue(meterOutR_, gainToDb(uiPeakR_));
        meters_.setValue(meterVoices_, static_cast<float>(engine_.activeSlotCount()));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        const float clamped = params_.info(index).clamp(plainValue);
        targets_[static_cast<std::size_t>(index)].store(clamped, std::memory_order_relaxed);
        if (index == kPreset) selectPreset();
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // Pad grid triggers from the surface buttons (`pad.01`..`pad.06`); the
    // audio thread drains them at the next block.
    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        (void)payload;
        if (actionId.size() <= 4 || actionId.substr(0, 4) != "pad.") return {};
        int pad = 0;
        for (const char c : actionId.substr(4)) {
            if (c < '0' || c > '9') return {};
            pad = pad * 10 + (c - '0');
        }
        if (pad >= 1 && pad <= kNumVoices) {
            padRequests_.fetch_or(1u << static_cast<unsigned>(pad - 1),
                                  std::memory_order_release);
        }
        return {};
    }

    // ---------------------------------------------------------------- state --
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagic);
        writer.writeU32(kStateVersion);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU32(version) || version > kStateVersion) return false;
        if (!reader.readU32(count) || count > static_cast<std::uint32_t>(kNumParams)) return false;

        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            if (!std::isfinite(normalised)) continue;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
            }
        }
        selectPreset();
        return true;
    }

  private:
    void handleEvent(const Event& event) noexcept {
        switch (event.type) {
            case EventType::ParamValue: {
                if (event.param < 0 || event.param >= kNumParams) break;
                const float plain = params_.denormalise(event.param, event.value);
                targets_[static_cast<std::size_t>(event.param)].store(
                    plain, std::memory_order_relaxed);
                // The audio thread cannot render a bank; the next message
                // thread call publishes it (same role as the original timer).
                if (event.param == kPreset) engine_.selectPreset(presetIndex());
                break;
            }
            case EventType::NoteOn:
                if (event.note >= 0 && event.value > 0.0f) {
                    const int voice = drumcore::DrumKit::voiceForNote(event.note);
                    if (voice >= 0) engine_.noteOn(voice, event.value, levelDb(voice));
                }
                break;
            case EventType::NoteOff:
                // One-shot drum voices keep their body; nothing to release.
                break;
            case EventType::Midi: {
                const std::uint8_t status = event.midi[0];
                const std::uint8_t data1 = event.midi[1];
                const std::uint8_t data2 = event.midi[2];
                const std::uint8_t kind = static_cast<std::uint8_t>(status & 0xF0u);
                if (kind == 0x90u && data2 > 0) {
                    const int voice = drumcore::DrumKit::voiceForNote(data1);
                    if (voice >= 0)
                        engine_.noteOn(voice, static_cast<float>(data2) / 127.0f, levelDb(voice));
                } else if (kind == 0xB0u && data1 == 123u) {
                    engine_.allNotesOff();
                }
                break;
            }
            case EventType::Transport:
                break;
        }
    }

    int presetIndex() const noexcept {
        const float raw = targets_[kPreset].load(std::memory_order_relaxed);
        const int last = std::max(0, drumcore::DrumKit::numPresets() - 1);
        return std::clamp(static_cast<int>(std::lround(raw)), 0, last);
    }

    // Message thread: selects the preset and makes sure its bank exists so
    // the audio thread can swap to it. paramChanged() is noexcept and the
    // render allocates, so a failed render keeps the current bank instead of
    // terminating the host.
    void selectPreset() noexcept {
        const int index = presetIndex();
        engine_.selectPreset(index);
        try {
            engine_.ensurePresetRendered(index);
        } catch (...) {
            // Out of memory or an unrenderable patch: stay on the old bank.
        }
    }

    float levelDb(int voice) const noexcept {
        const int index = kLevelKick + std::clamp(voice, 0, kNumVoices - 1);
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    float masterDb() const noexcept {
        return targets_[kMaster].load(std::memory_order_relaxed);
    }

    static float gainToDb(float gain) noexcept {
        return 20.0f * std::log10(std::max(gain, 1.0e-6f));
    }

    static constexpr std::uint32_t kStateMagic = 0x434D5244u; // "DRMC"
    static constexpr std::uint32_t kStateVersion = 1;

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterOutL_ = kInvalidMeter;
    MeterIndex meterOutR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_{};
    std::atomic<std::uint32_t> padRequests_{0};
    drumcore::DrumKit engine_;

    double sampleRate_ = kDefaultSampleRate;
    float uiPeakL_ = 0.0f;
    float uiPeakR_ = 0.0f;
};

} // namespace opk::plugins
