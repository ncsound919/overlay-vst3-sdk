#pragma once
#include "../dynamics/ICompressorModel.h"
#include "../dynamics/Detector.h"
#include "../dynamics/SidechainFilter.h"
#include "../dynamics/LookaheadDelay.h"
#include "../dynamics/GainComputer.h"
#include "../core/SmoothedParam.h"
#include "../core/OversamplingManager.h"
#include "../calibration/CalibrationProfile.h"
#include "../calibration/CalibrationSchema.h"
#include "../elements/VcaGain.h"
#include "../color/TransformerSaturator.h"

#include <array>
#include <vector>

namespace supercomp::dsp {

// API 2500: VCA RMS, real FF/FB taps (New/Old), Thrust loudness contour,
// ratio-dependent knee shapes and 2520 op-amp color (T2).
class Api2500Model final : public ICompressorModel {
public:
    [[nodiscard]] ModelId id() const noexcept override { return ModelId::Api2500; }
    void prepare(const ProcessSpec& spec) override;
    void reset() override;
    void setCalibration(const CalibrationProfile& profile) override;
    void updateParameters(const ModelParams& params) override;
    void process(ProcessContext& ctx, MeteringFrame& meters) override;
    [[nodiscard]] int latencySamples() const noexcept override { return os_.latencySamples() + lookahead_.latencySamples(); }

private:
    void processBlockStereo(ProcessContext& ctx, MeteringFrame& meters);
    float delayDry(int ch, float x) noexcept;

    ProcessSpec spec_{};
    ModelParams params_{};
    CalibrationProfile cal_{};
    Detector detector_;
    VcaGain vcaL_;
    VcaGain vcaR_;
    TransformerSaturator satL_;
    TransformerSaturator satR_;
    OversamplingManager os_;

    float grDb_ = 0.0f;
    bool cachedFeedback_ = false;
    float cachedKneeMult_ = 1.0f;
    // Thrust loudness contour (model-side prefilter, runs at the oversampled rate).
    // cachedThrustAmount_ < 0 means Thrust is off for the current detector mode.
    float cachedThrustAmount_ = -1.0f;
    float thrustLpL_ = 0.0f, thrustLpR_ = 0.0f; // low-shelf lowpass state
    float thrustHpL_ = 0.0f, thrustHpR_ = 0.0f; // high-shelf lowpass state
    // True feedback tap: previous post-VCA output sample (Old/FB topology).
    float fbTapL_ = 0.0f, fbTapR_ = 0.0f;
    SmoothedParam inputSmooth_, outputSmooth_, mixSmooth_;
    SidechainFilter scFilter_;   // input tap (base rate)
    SidechainFilter fbScFilter_; // feedback tap (oversampled rate)
    LookaheadDelay lookahead_;
    std::vector<float> scL_, scR_;

    std::array<std::vector<float>, 2> dryBuf_{};
    std::array<std::vector<float>, 2> procBuf_{};
    std::array<std::vector<float>, 2> wetBase_{};
    std::array<std::vector<float>, 2> dryDelay_{};
    std::array<int, 2> dryDelayPos_{{0, 0}};
};

} // namespace supercomp::dsp
