#pragma once

// Resonance Piano: OPK synth plugin wrapping resonance::PianoEngine from the
// Resonance workspace project (plugin/Source/PianoEngine.hpp). Fully
// JUCE-free physical piano model: hammer/string excitation, modal banks,
// sympathetic resonance, soundboard, microphone placement and analog stage.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <PianoEngine.hpp>
#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "opk_params.generated.h"

namespace opk::plugins {

class ResonancePianoPlugin final : public Plugin {
  public:
    enum Param : int {
        kHammerHardness = 0,
        kInharmonicity,
        kUnisonDetune,
        kSoundboardWarmth,
        kLidAngle,
        kSympathetic,
        kMicCloseY,
        kMicRoomY,
        kUnaCorda,
        kPedal,
        kLevel,
        kNumParams,
    };

    ResonancePianoPlugin() {
        static_assert(opk::generated::kResonancePianoParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerResonancePianoParams(params_);
        opk::generated::registerResonancePianoMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");

        for (int i = 0; i < kNumParams; ++i) {
            const opk::ParamInfo& info = params_.info(i);
            paramIds_[static_cast<std::size_t>(i)] = std::string(info.id);
            targets_[static_cast<std::size_t>(i)].store(info.defaultValue,
                                                        std::memory_order_relaxed);
            if (i != kPedal && i != kLevel) {
                paramMap_[paramIds_[static_cast<std::size_t>(i)]] = info.defaultValue;
            }
        }
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName, opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId, true};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        const int maxBlock = context.maxBlockSize > 0 ? context.maxBlockSize : kDefaultBlockSize;
        scratchL_.assign(static_cast<std::size_t>(maxBlock), 0.0f);
        scratchR_.assign(static_cast<std::size_t>(maxBlock), 0.0f);

        engine_.setSampleRate(static_cast<float>(sampleRate_));
        for (auto& smoother : smoothed_)
            smoother.setSampleRate(sampleRate_);
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setSmoothTimeMs(params_.info(i).smoothMs);
        }
        reset();

        // Warm the engine's internal buses and delay lines on the message
        // thread so the first audio block does not allocate.
        engine_.render(scratchL_.data(), scratchR_.data(), maxBlock);
        engine_.allNotesOff();
    }

    void reset() override {
        engine_.allNotesOff();
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setImmediate(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        pedal_ = targets_[kPedal].load(std::memory_order_relaxed) > 0.5f;
        lastPedal_ = pedal_;
        engine_.setSustain(pedal_);
        for (int i = 0; i < kNumParams; ++i) {
            if (i == kPedal || i == kLevel) continue;
            paramMap_[paramIds_[static_cast<std::size_t>(i)]] =
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
        }
        engine_.setParams(paramMap_);
        for (int i = 0; i < meters_.size(); ++i)
            meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const int frames = audio.numFrames;
        if (frames <= 0) return;
        if (static_cast<std::size_t>(frames) > scratchL_.size()) return;

        std::array<Note, kMaxNoteEvents> notes{};
        int noteCount = 0;
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            } else if ((event.type == EventType::NoteOn || event.type == EventType::NoteOff) &&
                       event.note >= 0 && event.note <= 127 && noteCount < kMaxNoteEvents) {
                notes[static_cast<std::size_t>(noteCount++)] = {
                    event.sampleOffset, event.note, event.value, event.type == EventType::NoteOn};
            }
        }

        updateParameters();

        float* const outL = audio.channels[0];
        float* const outR = audio.numChannels > 1 ? audio.channels[1] : scratchR_.data();

        // Render segment by segment so note events keep their sample offsets.
        int cursor = 0;
        for (int n = 0; n < noteCount; ++n) {
            const Note& note = notes[static_cast<std::size_t>(n)];
            const int offset = std::min(frames, std::max(cursor, note.offset));
            if (offset > cursor) renderSegment(outL, outR, cursor, offset - cursor);
            cursor = offset;

            if (note.on) {
                resonance::NoteEvent event;
                event.note = note.note;
                event.velocity = 1.0f + 126.0f * std::clamp(note.velocity, 0.0f, 1.0f);
                event.frequency =
                    440.0f * std::pow(2.0f, (static_cast<float>(note.note) - 69.0f) / 12.0f);
                event.params = &paramMap_;
                event.extras = &extras_;
                engine_.noteOn(event);
            } else {
                engine_.noteOff(note.note);
            }
        }
        if (cursor < frames) renderSegment(outL, outR, cursor, frames - cursor);

        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
            outL[i] *= level_;
            outR[i] *= level_;
            peakL = std::max(peakL, std::fabs(outL[i]));
            peakR = std::max(peakR, std::fabs(outR[i]));
            scope_.write(outL[i], outR[i]);
        }
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index >= 0 && index < kNumParams) {
            targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
        }
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
            }
        }
        return true;
    }

  private:
    static constexpr int kMaxNoteEvents = 64;

    struct Note {
        int offset = 0;
        int note = 60;
        float velocity = 0.0f;
        bool on = false;
    };

    void renderSegment(float* outL, float* outR, int offset, int count) noexcept {
        float* segmentL = outL + offset;
        float* segmentR = outR + offset;
        std::fill(segmentL, segmentL + count, 0.0f);
        std::fill(segmentR, segmentR + count, 0.0f);
        engine_.render(segmentL, segmentR, count);
    }

    void updateParameters() noexcept {
        bool dirty = false;
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setTarget(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
            const float value = smoothed_[static_cast<std::size_t>(i)].next();
            if (i == kPedal || i == kLevel) continue;
            auto it = paramMap_.find(paramIds_[static_cast<std::size_t>(i)]);
            if (it != paramMap_.end() && it->second != value) {
                it->second = value;
                dirty = true;
            }
        }
        level_ = smoothed_[kLevel].next();

        pedal_ = smoothed_[kPedal].next() > 0.5f;
        if (pedal_ != lastPedal_) {
            engine_.setSustain(pedal_);
            lastPedal_ = pedal_;
        }
        if (dirty) engine_.setParams(paramMap_);
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<synth_foundation::SmoothedValue, kNumParams> smoothed_{};
    std::array<std::atomic<float>, kNumParams> targets_{};
    std::array<std::string, kNumParams> paramIds_{};

    resonance::PianoEngine engine_;
    resonance::ParamMap paramMap_;
    resonance::EngineExtras extras_;
    std::vector<float> scratchL_;
    std::vector<float> scratchR_;

    double sampleRate_ = kDefaultSampleRate;
    float level_ = 0.8f;
    bool pedal_ = false;
    bool lastPedal_ = false;
};

} // namespace opk::plugins
