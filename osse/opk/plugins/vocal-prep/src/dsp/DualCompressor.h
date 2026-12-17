#pragma once
// Two serial compressor stages built on the SuperComp dynamics core
// (src/dsp/supercomp, vendored from C:/Users/Asus/Downloads/SuperComp).
//
// Each stage can use any of the ten circuit models. Oversampling is fixed to
// None and lookahead to 0 ms so the stage adds no latency and the host PDC
// never moves; the models' own gain elements, ballistics and colour stay.

#include "supercomp/SuperCompDSP.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>

namespace vocalprep {

struct CompStageSettings {
    bool on = false;
    int model = 0;
    float thresholdDb = -18.0f;
    float ratio = 4.0f;
    float attackMs = 10.0f;
    float releaseMs = 100.0f;
    float kneeDb = 6.0f;
    float makeupDb = 0.0f;
    float mixPct = 100.0f;
};

class DualCompressor {
  public:
    static constexpr int kStages = 2;
    static constexpr int kNumModels = 10;

    void prepare(double sampleRate, int maxBlockSize) {
        spec_.sampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
        spec_.maximumBlockSize = std::max(1, maxBlockSize);
        spec_.numChannels = 2;

        for (int stage = 0; stage < kStages; ++stage) {
            for (int model = 0; model < kNumModels; ++model) {
                auto& slot = models_[static_cast<std::size_t>(stage)][static_cast<std::size_t>(model)];
                slot = registry_.create(supercomp::dsp::kAllModelIds[static_cast<std::size_t>(model)]);
                if (!slot) continue;
                slot->prepare(spec_);
                supercomp::dsp::CalibrationProfile profile;
                profile.modelId = supercomp::dsp::kAllModelIds[static_cast<std::size_t>(model)];
                slot->setCalibration(profile);
                slot->reset();
            }
            activeModel_[static_cast<std::size_t>(stage)] = -1;
            active_[static_cast<std::size_t>(stage)] = nullptr;
            reduction_[static_cast<std::size_t>(stage)].store(0.0f, std::memory_order_relaxed);
            auto& sm = smoothing_[static_cast<std::size_t>(stage)];
            const auto& st = settings_[static_cast<std::size_t>(stage)];
            sm = {st.thresholdDb, st.ratio, st.kneeDb, st.on ? 1.0f : 0.0f};
        }
    }

    void reset() {
        for (int stage = 0; stage < kStages; ++stage) {
            const auto s = static_cast<std::size_t>(stage);
            auto* model = active_[s];
            if (model) model->reset();
            reduction_[s].store(0.0f, std::memory_order_relaxed);
            // A transport reset is not a parameter move: snap the ramps.
            auto& sm = smoothing_[s];
            const auto& st = settings_[s];
            sm = {st.thresholdDb, st.ratio, st.kneeDb, st.on ? 1.0f : 0.0f};
            if (model) model->updateParameters(effectiveParams(stage));
        }
    }

    void setStage(int stage, const CompStageSettings& settings) {
        if (stage < 0 || stage >= kStages) return;
        const auto s = static_cast<std::size_t>(stage);
        const int model = std::clamp(settings.model, 0, kNumModels - 1);
        const bool modelChanged = model != activeModel_[s];
        // Per-block parameter updates used to re-parse every model's switches
        // on the audio thread. Only touch the model when something changed.
        if (!modelChanged && sameSettings(settings, settings_[s])) return;
        settings_[s] = settings;
        auto& sm = smoothing_[s];

        if (modelChanged) {
            activeModel_[s] = model;
            auto* next = models_[s][static_cast<std::size_t>(model)].get();
            active_[s] = next;
            if (next) next->reset();
            // Never ramp parameters across a model switch: the new circuit
            // starts at the requested settings.
            sm.thresholdDb = settings.thresholdDb;
            sm.ratio = settings.ratio;
            sm.kneeDb = settings.kneeDb;
        }

        auto* active = active_[s];
        if (active) active->updateParameters(effectiveParams(stage));
    }

    void process(float* left, float* right, int numChannels, int numSamples) {
        if (left == nullptr || numSamples <= 0) return;
        float* channels[2] = {left, right != nullptr ? right : left};

        supercomp::dsp::ProcessContext context;
        context.channels = channels;
        context.sidechain = nullptr;
        context.numChannels = std::clamp(numChannels, 1, 2);
        context.numSamples = numSamples;
        context.sampleRate = spec_.sampleRate;
        context.bypassed = false;

        for (int stage = 0; stage < kStages; ++stage) {
            const auto s = static_cast<std::size_t>(stage);
            auto* active = active_[s];
            if (!active) {
                smoothing_[s].fade = 0.0f;
                reduction_[s].store(0.0f, std::memory_order_relaxed);
                continue;
            }

            const auto& st = settings_[s];
            auto& sm = smoothing_[s];
            bool moved = false;

            // Threshold/ratio/knee ramp at block rate; the models read them
            // raw, so a host jump would step the gain computer.
            if (sm.thresholdDb != st.thresholdDb || sm.ratio != st.ratio ||
                sm.kneeDb != st.kneeDb) {
                if (!st.on && sm.fade <= 0.0f) {
                    sm.thresholdDb = st.thresholdDb;
                    sm.ratio = st.ratio;
                    sm.kneeDb = st.kneeDb;
                } else {
                    const float c = rampCoeff(numSamples, kParamRampSeconds);
                    sm.thresholdDb += (st.thresholdDb - sm.thresholdDb) * c;
                    sm.ratio += (st.ratio - sm.ratio) * c;
                    sm.kneeDb += (st.kneeDb - sm.kneeDb) * c;
                    if (std::fabs(st.thresholdDb - sm.thresholdDb) < 1.0e-3f)
                        sm.thresholdDb = st.thresholdDb;
                    if (std::fabs(st.ratio - sm.ratio) < 1.0e-3f) sm.ratio = st.ratio;
                    if (std::fabs(st.kneeDb - sm.kneeDb) < 1.0e-3f) sm.kneeDb = st.kneeDb;
                    moved = true;
                }
            }

            // On/off is a mix crossfade: the model's own smoothed mix blends
            // its latency-compensated dry with the wet path, so bypass never
            // steps the gain reduction or makeup.
            const float fadeTarget = st.on ? 1.0f : 0.0f;
            if (sm.fade != fadeTarget) {
                const float c = rampCoeff(numSamples, kFadeRampSeconds);
                sm.fade += (fadeTarget - sm.fade) * c;
                if (std::fabs(fadeTarget - sm.fade) < 1.0e-3f) sm.fade = fadeTarget;
                moved = true;
            }

            if (moved) active->updateParameters(effectiveParams(stage));

            if (!st.on && sm.fade <= 0.0f) {
                reduction_[s].store(0.0f, std::memory_order_relaxed);
                continue;
            }

            supercomp::dsp::MeteringFrame frame{};
            active->process(context, frame);
            reduction_[s].store(frame.gainReductionDb, std::memory_order_relaxed);
        }
    }

    float gainReductionDb(int stage) const {
        if (stage < 0 || stage >= kStages) return 0.0f;
        return reduction_[static_cast<std::size_t>(stage)].load(std::memory_order_relaxed);
    }

    int latencySamples() const {
        int latency = 0;
        for (int stage = 0; stage < kStages; ++stage) {
            const auto* active = active_[static_cast<std::size_t>(stage)];
            if (active) latency = std::max(latency, active->latencySamples());
        }
        return latency;
    }

    double sampleRate() const { return spec_.sampleRate; }

  private:
    static bool sameSettings(const CompStageSettings& a, const CompStageSettings& b) noexcept {
        return a.on == b.on && a.model == b.model && a.thresholdDb == b.thresholdDb &&
               a.ratio == b.ratio && a.attackMs == b.attackMs && a.releaseMs == b.releaseMs &&
               a.kneeDb == b.kneeDb && a.makeupDb == b.makeupDb && a.mixPct == b.mixPct;
    }

    static supercomp::dsp::ModelParams buildParams(const CompStageSettings& settings, int model) {
        supercomp::dsp::ModelParams p;
        p.model = supercomp::dsp::kAllModelIds[static_cast<std::size_t>(model)];
        p.inputGainDb = 0.0f;
        p.thresholdDb = settings.thresholdDb;
        p.ratio = settings.ratio;
        p.attackMs = settings.attackMs;
        p.releaseMs = settings.releaseMs;
        p.kneeDb = settings.kneeDb;
        p.outputGainDb = settings.makeupDb;
        p.saturationPct = 0.0f;
        p.saturationEnabled = false;
        p.oversampling = supercomp::dsp::OversamplingMode::None;
        p.mixPct = settings.mixPct;
        p.autoGain = false;
        p.bypass = false;
        p.sidechain.enabled = true;
        p.sidechain.lookaheadMs = 0.0f;
        p.sidechain.hpfHz = 60.0f;
        return p;
    }

    // Block-rate view of the stage: the parameters the gain computer reads
    // raw are ramped, and the mix carries the on/off bypass fade.
    struct StageSmoothing {
        float thresholdDb = -18.0f;
        float ratio = 4.0f;
        float kneeDb = 6.0f;
        float fade = 0.0f; // 1 = fully engaged, 0 = fully bypassed
    };

    supercomp::dsp::ModelParams effectiveParams(int stage) const {
        const auto s = static_cast<std::size_t>(stage);
        const auto& sm = smoothing_[s];
        auto p = buildParams(settings_[s], activeModel_[s]);
        p.thresholdDb = sm.thresholdDb;
        p.ratio = sm.ratio;
        p.kneeDb = sm.kneeDb;
        p.mixPct = settings_[s].mixPct * sm.fade;
        return p;
    }

    float rampCoeff(int numSamples, float seconds) const noexcept {
        const double tau = static_cast<double>(std::max(1.0e-4f, seconds)) *
                           std::max(1.0, spec_.sampleRate);
        return static_cast<float>(1.0 - std::exp(-static_cast<double>(numSamples) / tau));
    }

    static constexpr float kParamRampSeconds = 0.020f;
    static constexpr float kFadeRampSeconds = 0.030f;

    supercomp::dsp::ModelRegistry registry_;
    supercomp::dsp::ProcessSpec spec_{};
    std::array<std::array<std::unique_ptr<supercomp::dsp::ICompressorModel>, kNumModels>, kStages>
        models_{};
    std::array<supercomp::dsp::ICompressorModel*, kStages> active_{nullptr, nullptr};
    std::array<int, kStages> activeModel_{-1, -1};
    std::array<CompStageSettings, kStages> settings_{};
    std::array<StageSmoothing, kStages> smoothing_{};
    std::array<std::atomic<float>, kStages> reduction_{};
};

} // namespace vocalprep
