#pragma once

#include "../dynamics/ICompressorModel.h"
#include "../dynamics/Detector.h"
#include "../dynamics/GainComputer.h"
#include "../dynamics/SidechainFilter.h"
#include "../dynamics/LookaheadDelay.h"
#include "../core/SmoothedParam.h"
#include "../core/OversamplingManager.h"
#include "../calibration/CalibrationProfile.h"
#include "../elements/FetVvr.h"
#include "../color/TransformerSaturator.h"

#include <array>
#include <vector>

namespace supercomp::dsp {

// 1176: FET VVR feedback limiter (T2 vertical slice).
// Signal path: input trim -> [OS up] -> FET VVR gain -> transformer/saturator -> [OS down] -> makeup/mix.
// Control: feedback-style detector tap (post-GR/pre-output) drives FET control voltage.
class Ua1176Model final : public ICompressorModel {
public:
    [[nodiscard]] ModelId id() const noexcept override { return ModelId::Ua1176; }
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
    FetVvr fetL_;
    FetVvr fetR_;
    TransformerSaturator satL_;
    TransformerSaturator satR_;
    OversamplingManager os_;

    float grDb_ = 0.0f;
    float fbCtrl_ = 0.0f;
    float cachedRatio_ = 4.0f;
    bool cachedAllButtons_ = false;
    float grSpanDb_ = 30.0f;
    float ratioExp_ = 0.0f;
    float ratioDrive_ = 1.0f;
    bool servo_ = false;
    SmoothedParam inputSmooth_, outputSmooth_, mixSmooth_;
    SidechainFilter scFilter_;    // base-rate SC filter (listen/audition path)
    SidechainFilter scFilterOs_;  // OS-rate SC filter for true feedback detector tap
    LookaheadDelay lookahead_;
    std::vector<float> scL_, scR_;

    std::array<std::vector<float>, 2> dryBuf_{};
    std::array<std::vector<float>, 2> procBuf_{};
    std::array<std::vector<float>, 2> wetBase_{}; // preallocated RT scratch
    std::array<std::vector<float>, 2> dryDelay_{};
    std::array<int, 2> dryDelayPos_{{0, 0}};
};

} // namespace supercomp::dsp
