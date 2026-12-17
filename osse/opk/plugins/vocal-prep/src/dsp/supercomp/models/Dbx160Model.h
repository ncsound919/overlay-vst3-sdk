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

// dbx 160: Blackmer VCA feedforward, true RMS detector (Infinity is the
// ~120:1 ratio position), OverEasy/Hard knee law and program-dependent
// attack/release (T2).
class Dbx160Model final : public ICompressorModel {
public:
    [[nodiscard]] ModelId id() const noexcept override { return ModelId::Dbx160; }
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
    bool cachedOverEasy_ = false;
    bool cachedInfinity_ = false;
    float overEasyWidthDb_ = 8.0f;
    float rmsWindowMs_ = 10.0f;
    float attackScale_ = 1.0f;
    float releaseScale_ = 1.0f;
    // Program-dependent release memory (sustained GR slows recovery).
    float releaseMemory_ = 0.0f;
    float progRelAmount_ = 0.8f;
    SmoothedParam inputSmooth_, outputSmooth_, mixSmooth_;
    SidechainFilter scFilter_;
    LookaheadDelay lookahead_;
    std::vector<float> scL_, scR_;

    std::array<std::vector<float>, 2> dryBuf_{};
    std::array<std::vector<float>, 2> procBuf_{};
    std::array<std::vector<float>, 2> wetBase_{};
    std::array<std::vector<float>, 2> dryDelay_{};
    std::array<int, 2> dryDelayPos_{{0, 0}};
};

} // namespace supercomp::dsp
