#pragma once

// Ambios Pad: OPK synth plugin wrapping the JUCE-free ambios::PadEngine from
// the Ambios workspace project (PadEngine.h). Eight voices, up to seven
// unison oscillators per voice, band-limited wavetable engine.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include <PadEngine.h>
#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "opk_params.generated.h"

namespace opk::plugins {

class AmbiosPadPlugin final : public Plugin {
  public:
    enum Param : int {
        kMorph = 0,
        kDetune,
        kUnison,
        kStereoSpread,
        kSubLevel,
        kMotion,
        kAttack,
        kDecay,
        kSustain,
        kRelease,
        kLevel,
        kNumParams,
    };

    AmbiosPadPlugin() noexcept {
        static_assert(opk::generated::kAmbiosPadParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerAmbiosPadParams(params_);
        opk::generated::registerAmbiosPadMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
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
        scratchR_.assign(static_cast<std::size_t>(maxBlock), 0.0f);

        // Wavetable construction is expensive: cache it per sample rate.
        if (!tables_ || tableSampleRate_ != sampleRate_) {
            tables_ = ambios::PadTables::build(sampleRate_);
            tableSampleRate_ = sampleRate_;
        }
        engine_.prepare(sampleRate_, tables_);

        for (auto& smoother : smoothed_)
            smoother.setSampleRate(sampleRate_);
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setSmoothTimeMs(params_.info(i).smoothMs);
        }
        reset();
    }

    void reset() override {
        engine_.reset(1);
        std::fill(scratchR_.begin(), scratchR_.end(), 0.0f);
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setImmediate(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        for (int i = 0; i < meters_.size(); ++i)
            meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const int frames = audio.numFrames;
        if (frames <= 0) return;
        if (static_cast<std::size_t>(frames) > scratchR_.size()) return; // beyond prepared max

        std::array<ambios::NoteEvent, kMaxNoteEvents> noteEvents{};
        int noteCount = 0;
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            } else if ((event.type == EventType::NoteOn || event.type == EventType::NoteOff) &&
                       event.note >= 0 && event.note <= 127 && noteCount < kMaxNoteEvents) {
                noteEvents[static_cast<std::size_t>(noteCount++)] = {
                    event.sampleOffset, event.note, event.value, event.type == EventType::NoteOn};
            }
        }

        updateParams();

        float* const outL = audio.channels[0];
        float* const outR = audio.numChannels > 1 ? audio.channels[1] : scratchR_.data();
        engine_.process(outL, outR, frames, noteEvents.data(), noteCount);

        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
            peakL = std::max(peakL, std::fabs(outL[i]));
            peakR = std::max(peakR, std::fabs(outR[i]));
            scope_.write(outL[i], outR[i]);
        }
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
        (void)context;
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

    void updateParams() noexcept {
        for (int p = 0; p < kNumParams; ++p) {
            smoothed_[static_cast<std::size_t>(p)].setTarget(
                targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed));
        }

        ambios::PadParams pad;
        pad.morph = smoothed_[kMorph].next();
        pad.detuneCents = smoothed_[kDetune].next();
        pad.unison = std::round(smoothed_[kUnison].next());
        pad.stereoSpread = smoothed_[kStereoSpread].next();
        pad.subLevel = smoothed_[kSubLevel].next();
        pad.motion = smoothed_[kMotion].next();
        pad.attackSec = smoothed_[kAttack].next();
        pad.decaySec = smoothed_[kDecay].next();
        pad.sustain = smoothed_[kSustain].next();
        pad.releaseSec = smoothed_[kRelease].next();
        pad.level = smoothed_[kLevel].next();
        engine_.setParams(pad);
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<synth_foundation::SmoothedValue, kNumParams> smoothed_{};
    std::array<std::atomic<float>, kNumParams> targets_{};

    ambios::PadEngine engine_;
    std::shared_ptr<const ambios::PadTables> tables_;
    double tableSampleRate_ = 0.0;
    std::vector<float> scratchR_;

    double sampleRate_ = kDefaultSampleRate;
};

} // namespace opk::plugins
