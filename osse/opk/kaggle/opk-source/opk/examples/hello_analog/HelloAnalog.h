#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <span>

#include <AnalogCore.hpp>
#include <opk/plugin.h>
#include <opk/profile.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <opk/version.h>
#include <synth_foundation/SmoothedValue.h>

#include "opk_params.generated.h"

namespace opk::examples {

// Minimal OPK effect: stereo transistor ladder + analog output stage.
// It exists to prove the core contract end to end: parameters, events,
// smoothing, processing, state, determinism.
class HelloAnalog final : public Plugin {
  public:
    enum Param : int {
        kCutoff = 0,
        kResonance,
        kDrive,
        kLevel,
        kNumParams,
    };

    HelloAnalog() noexcept {
        static_assert(opk::generated::kHelloAnalogParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerHelloAnalogParams(params_);
        opk::generated::registerHelloAnalogMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");

        std::array<float, 96> grid{};
        for (std::size_t i = 0; i < grid.size(); ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(grid.size() - 1);
            grid[i] = 20.0f * std::pow(1000.0f, t); // 20 Hz .. 20 kHz, log spaced
        }
        response_.setFrequencyGrid(grid.data(), static_cast<int>(grid.size()));
        updateResponse();

        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        // One LFO routed to cutoff: the adapter ticks it every block, so the
        // filter breathes without any plugin-side clock.
        modLfo_ = modulation_.addSource({"lfo1", "LFO 1", ModSourceKind::Lfo, true});
        if (modLfo_ >= 0) {
            if (auto* oscillator = modulation_.lfo(modLfo_)) {
                oscillator->setShape(synth_foundation::Lfo::Shape::Sine);
                oscillator->setRateHz(0.5f);
            }
            modulation_.addRoute({modLfo_, kCutoff, 0.1f});
        }
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName,
                                      opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId, false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }
    ResponseCurve* response() noexcept override { return &response_; }
    ModMatrix* modulation() noexcept override { return &modulation_; }

    // Main in/out plus an optional sidechain input. The sidechain keys the
    // filter cutoff, so a host can duck the tone from another track.
    int numBuses() const noexcept override { return 3; }
    BusInfo busInfo(int index) const noexcept override {
        switch (index) {
        case 0:
            return BusInfo{"main_in", "Main In", BusDirection::Input, BusKind::Main, 1, 2, false};
        case 1:
            return BusInfo{"sidechain", "Sidechain", BusDirection::Input, BusKind::Sidechain,
                           1, 2, true};
        case 2:
            return BusInfo{"main_out", "Main Out", BusDirection::Output, BusKind::Main, 1, 2,
                           false};
        default:
            return {};
        }
    }

    OPK_NONBLOCKING void processBuses(const ProcessContext& context, const AudioBuses& buses,
                                      std::span<const Event> events) noexcept override {
        // Sidechain envelope (RMS) for this block. An inactive bus is invalid.
        float key = 0.0f;
        if (buses.inputs.size() > 1 && buses.inputs[1].valid()) {
            const AudioBlock& sidechain = buses.inputs[1];
            double sum = 0.0;
            for (int channel = 0; channel < sidechain.numChannels; ++channel) {
                for (int i = 0; i < sidechain.numFrames; ++i) {
                    const float v = sidechain.channels[channel][i];
                    sum += static_cast<double>(v) * v;
                }
            }
            const double count =
                static_cast<double>(sidechain.numChannels) * sidechain.numFrames;
            if (count > 0.0) key = static_cast<float>(std::sqrt(sum / count));
        }
        sidechainTarget_ = std::min(1.0f, key * 4.0f);
        process(context, buses.outputs.empty() ? AudioBlock{} : buses.outputs[0], events);
    }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        for (auto& smoother : smoothed_)
            smoother.setSampleRate(sampleRate_);
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setSmoothTimeMs(params_.info(i).smoothMs);
        }
        updateResponse();
        reset();
    }

    void reset() override {
        ladderL_.reset();
        ladderR_.reset();
        outL_.reset();
        outR_.reset();
        outL_.prepare(static_cast<float>(sampleRate_), 5.0f, 18000.0f);
        outR_.prepare(static_cast<float>(sampleRate_), 5.0f, 18000.0f);
        outL_.setNoise(-105.0f, -115.0f);
        outR_.setNoise(-105.0f, -115.0f);
        outL_.noise.seed(0x1234567u);
        outR_.noise.seed(0x7654321u);

        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setImmediate(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        for (int i = 0; i < meters_.size(); ++i) {
            meters_.setValue(i, meters_.info(i).min);
        }
        scope_.clear();
        sidechainTarget_ = 0.0f;
        sidechain_ = 0.0f;
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        OPK_PROFILE_SCOPE("HelloAnalog::process");
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const float fs =
            static_cast<float>(context.sampleRate > 0.0 ? context.sampleRate : sampleRate_);
        const int channels = audio.numChannels;
        const int frames = audio.numFrames;

        std::size_t eventIndex = 0;
        float drive = smoothed_[kDrive].getCurrent();
        float levelGain = 1.0f;
        float peakL = 0.0f;
        float peakR = 0.0f;

        for (int i = 0; i < frames; ++i) {
            // Sample-accurate parameter events.
            while (eventIndex < events.size() && events[eventIndex].sampleOffset <= i) {
                const Event& event = events[eventIndex++];
                if (event.type == EventType::ParamValue && event.param >= 0 &&
                    event.param < kNumParams) {
                    targets_[static_cast<std::size_t>(event.param)].store(
                        params_.denormalise(event.param, event.value), std::memory_order_relaxed);
                }
            }

            // Control-rate update (every 16 samples).
            if ((i & 15) == 0) {
                for (int p = 0; p < kNumParams; ++p) {
                    smoothed_[static_cast<std::size_t>(p)].setTarget(
                        targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed));
                }
                const float cutoff = smoothed_[kCutoff].next();
                const float resonance = smoothed_[kResonance].next();
                drive = smoothed_[kDrive].next();
                const float levelDb = smoothed_[kLevel].next();
                // The sidechain keys the cutoff with its own smoothing.
                sidechain_ += (sidechainTarget_ - sidechain_) * 0.05f;
                const float keyedCutoff =
                    std::min(0.45f * fs, cutoff * (1.0f + 6.0f * sidechain_));
                ladderL_.set(keyedCutoff, resonance, drive, fs);
                ladderR_.set(keyedCutoff, resonance, drive, fs);
                levelGain = std::pow(10.0f, levelDb * 0.05f);
            }

            float left = audio.channels[0][i];
            float right = channels > 1 ? audio.channels[1][i] : left;

            left = ladderL_.process(left) * levelGain;
            right = ladderR_.process(right) * levelGain;

            const float sampleL = outL_.process(left, drive, fs);
            audio.channels[0][i] = sampleL;
            peakL = std::max(peakL, std::fabs(sampleL));

            float sampleR = sampleL;
            if (channels > 1) {
                sampleR = outR_.process(right, drive, fs);
                audio.channels[1][i] = sampleR;
            }
            peakR = std::max(peakR, std::fabs(sampleR));
            scope_.write(sampleL, sampleR);
        }

        // Publish block peaks in dBFS. Atomics only: wait-free on the audio
        // thread, best-effort for the UI.
        constexpr float kMeterFloor = 1e-6f;
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, kMeterFloor)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, kMeterFloor)));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index >= 0 && index < kNumParams) {
            targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
            if (index == kCutoff || index == kResonance) updateResponse();
        }
    }

    void saveState(StateWriter& writer) const override {
        OPK_PROFILE_SCOPE("HelloAnalog::saveState");
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
    }

    bool loadState(StateReader& reader) override {
        OPK_PROFILE_SCOPE("HelloAnalog::loadState");
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;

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

    float target(int index) const noexcept {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    float paramValue(ParamIndex index) const noexcept override { return target(index); }

    // Factory programs: a tiny bank so hosts can enumerate and recall presets.
    static constexpr int kNumPrograms = 3;
    int numPrograms() const override { return kNumPrograms; }
    const char* programName(int index) const override {
        static constexpr const char* kNames[kNumPrograms] = {"Init", "Dark", "Bright"};
        return index >= 0 && index < kNumPrograms ? kNames[index] : nullptr;
    }
    int currentProgram() const override { return currentProgram_; }
    void setProgram(int index) override {
        if (index < 0 || index >= kNumPrograms) return;
        currentProgram_ = index;
        static constexpr float kCutoffs[kNumPrograms] = {1800.0f, 300.0f, 12000.0f};
        static constexpr float kDrives[kNumPrograms] = {0.2f, 0.6f, 0.1f};
        paramChanged(kCutoff, kCutoffs[index]);
        paramChanged(kDrive, kDrives[index]);
    }

  private:
    // Linear approximation of the 4-pole TPT ladder with feedback, evaluated at
    // the digital frequency. Used to draw the response curve on the message
    // thread, never on the audio thread.
    static float ladderResponseDb(float hz, float cutoff, float resonance,
                                  float sampleRate) noexcept {
        constexpr float kPi = 3.14159265358979323846f;
        const float sr = std::max(8000.0f, sampleRate);
        const float fc = std::min(std::max(cutoff, 10.0f), 0.45f * sr);
        const float g = std::tan(kPi * fc / sr);
        const float G = g / (1.0f + g);

        const float w = 2.0f * kPi * hz / sr;
        const std::complex<float> z(std::cos(w), -std::sin(w)); // e^-jw
        const std::complex<float> h1 = (G * (1.0f + z)) / (1.0f + (G - 1.0f) * z);
        const std::complex<float> h4 = h1 * h1 * h1 * h1;
        const float k = 4.8f * std::max(0.0f, std::min(1.0f, resonance));
        const std::complex<float> h = h4 / (1.0f + k * h4);
        return 20.0f * std::log10(std::max(1e-6f, std::abs(h)));
    }

    void updateResponse() noexcept {
        const float cutoff = targets_[kCutoff].load(std::memory_order_relaxed);
        const float resonance = targets_[kResonance].load(std::memory_order_relaxed);
        const float sr = static_cast<float>(sampleRate_);
        for (int i = 0; i < response_.pointCount(); ++i) {
            response_.setGainDb(i, ladderResponseDb(response_.frequency(i), cutoff, resonance, sr));
        }
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    ResponseCurve response_;
    std::array<synth_foundation::SmoothedValue, kNumParams> smoothed_{};
    std::array<std::atomic<float>, kNumParams> targets_{};

    analog::Ladder ladderL_{};
    analog::Ladder ladderR_{};
    analog::OutputStage outL_{};
    analog::OutputStage outR_{};

    double sampleRate_ = kDefaultSampleRate;
    // Sidechain key envelope: target set once per block, smoothed per control
    // block. Audio-thread only.
    float sidechainTarget_ = 0.0f;
    float sidechain_ = 0.0f;
    // Adapter-driven modulation (LFO -> cutoff in this example).
    ModMatrix modulation_;
    int modLfo_ = -1;
    int currentProgram_ = 0;
};

} // namespace opk::examples
