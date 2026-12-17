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
#include "../elements/DiodeBridge.h"
#include "../color/TransformerSaturator.h"

#include <array>
#include <vector>

namespace supercomp::dsp {

// 33609: Discrete diode-bridge compressor/limiter (2254 lineage).
// LOCKED as diode-bridge, feedback topology. COMP/COMP+LIM, MAN/A1/A2 recovery.
class Neve33609Model final : public ICompressorModel {
public:
    [[nodiscard]] ModelId id() const noexcept override { return ModelId::Neve33609; }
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
    DiodeBridge bridgeL_;
    DiodeBridge bridgeR_;
    TransformerSaturator satL_;
    TransformerSaturator satR_;
    OversamplingManager os_;

    float grDb_ = 0.0f;
    float grFastDb_ = 0.0f;
    float grSlowDb_ = 0.0f;
    float programState_ = 0.0f;
    float limGrDb_ = 0.0f;
    float fbCtrl_ = 0.0f;
    bool cachedLimiter_ = false;
    int cachedRecoveryMode_ = 0; // 0=MAN,1=A1,2=A2
    float a1FastMs_ = 100.0f, a1SlowMs_ = 2000.0f;
    float a2FastMs_ = 50.0f,  a2SlowMs_ = 5000.0f;
    float limThreshOffDb_ = 12.0f;
    float bridgeSpanDb_ = 30.0f; // control range: fbCtrl 0..1 maps to this many dB of bridge attenuation
    float thresholdOffsetDb_ = 0.0f;
    float kneeOffsetDb_ = 0.0f;
    SmoothedParam inputSmooth_, outputSmooth_, mixSmooth_;
    SidechainFilter scFilter_;
    SidechainFilter scFilterOs_;
    LookaheadDelay lookahead_;
    std::vector<float> scL_, scR_;

    std::array<std::vector<float>, 2> dryBuf_{};
    std::array<std::vector<float>, 2> procBuf_{};
    std::array<std::vector<float>, 2> wetBase_{};
    std::array<std::vector<float>, 2> dryDelay_{};
    std::array<int, 2> dryDelayPos_{{0, 0}};
};

} // namespace supercomp::dsp
