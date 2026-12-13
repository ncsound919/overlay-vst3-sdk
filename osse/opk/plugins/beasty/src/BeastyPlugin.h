#pragma once

// Beasty: OPK synth plugin wrapping ms::Engine from the Beasty workspace
// project (plugin/Source/Dsp.h). JUCE-free DSP: three oscillators, classic
// filters, dual envelopes, drift, unison, arpeggiator and FX.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

// BeastyTools.h calls juce::jlimit; provide just that helper so the DSP
// header stays JUCE-free here (no JUCE is linked into OPK).
namespace juce {
template <typename T> constexpr T jlimit(T lower, T upper, T value) noexcept {
    return value < lower ? lower : (value > upper ? upper : value);
}
} // namespace juce

#include <Dsp.h>
#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "opk_params.generated.h"

namespace opk::plugins {

class BeastyPlugin final : public Plugin {
  public:
    enum Param : int {
        kCutoff = 0,
        kResonance,
        kDrive,
        kEnvAmount,
        kFilterAttack,
        kFilterDecay,
        kFilterSustain,
        kFilterRelease,
        kDrift,
        kUnison,
        kStereoSpread,
        kMaster,
        kNumParams,
    };

    BeastyPlugin() {
        static_assert(opk::generated::kBeastyParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerBeastyParams(params_);
        opk::generated::registerBeastyMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
            lastValues_[static_cast<std::size_t>(i)] = -1.0e30f;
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
        maxBlock_ = context.maxBlockSize > 0 ? context.maxBlockSize : kDefaultBlockSize;
        scratchR_.assign(static_cast<std::size_t>(maxBlock_), 0.0f);

        engine_.prepare(sampleRate_);
        for (auto& smoother : smoothed_)
            smoother.setSampleRate(sampleRate_);
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setSmoothTimeMs(params_.info(i).smoothMs);
        }
        reset();
    }

    void reset() override {
        engine_.allNotesOff();
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setImmediate(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
            lastValues_[static_cast<std::size_t>(i)] = -1.0e30f;
        }
        updateParameters();
        engine_.allNotesOff();
        for (int i = 0; i < meters_.size(); ++i)
            meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const int frames = audio.numFrames;
        if (frames <= 0 || frames > maxBlock_) return;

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

        int cursor = 0;
        for (int n = 0; n < noteCount; ++n) {
            const Note& note = notes[static_cast<std::size_t>(n)];
            const int offset = std::min(frames, std::max(cursor, note.offset));
            if (offset > cursor) renderSegment(outL, outR, cursor, offset - cursor);
            cursor = offset;

            if (note.on) {
                engine_.noteOn(note.note, std::clamp(note.velocity, 0.0f, 1.0f));
            } else {
                engine_.noteOff(note.note);
            }
        }
        if (cursor < frames) renderSegment(outL, outR, cursor, frames - cursor);

        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < frames; ++i) {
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

    void updateParameters() noexcept {
        bool dirty = false;
        for (int i = 0; i < kNumParams; ++i) {
            auto& smoother = smoothed_[static_cast<std::size_t>(i)];
            smoother.setTarget(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
            const float value = smoother.next();
            if (value != lastValues_[static_cast<std::size_t>(i)]) {
                lastValues_[static_cast<std::size_t>(i)] = value;
                dirty = true;
            }
        }
        if (!dirty) return;

        ms::Params p = engineParams_;
        p.cutoffHz = lastValues_[kCutoff];
        p.resonance = lastValues_[kResonance];
        p.drive = lastValues_[kDrive];
        p.envAmount = lastValues_[kEnvAmount];
        p.fA = lastValues_[kFilterAttack];
        p.fD = lastValues_[kFilterDecay];
        p.fS = lastValues_[kFilterSustain];
        p.fR = lastValues_[kFilterRelease];
        p.drift = lastValues_[kDrift];
        p.unison = std::max(1, static_cast<int>(std::lround(lastValues_[kUnison])));
        p.stereoSpread = lastValues_[kStereoSpread];
        p.master = lastValues_[kMaster];
        engine_.setParams(p);
        engineParams_ = p;
    }

    void renderSegment(float* outL, float* outR, int offset, int count) noexcept {
        engine_.render(outL + offset, outR + offset, count);
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<synth_foundation::SmoothedValue, kNumParams> smoothed_{};
    std::array<std::atomic<float>, kNumParams> targets_{};
    std::array<float, kNumParams> lastValues_{};

    ms::Engine engine_;
    ms::Params engineParams_{};
    std::vector<float> scratchR_;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlock_ = kDefaultBlockSize;
};

} // namespace opk::plugins
