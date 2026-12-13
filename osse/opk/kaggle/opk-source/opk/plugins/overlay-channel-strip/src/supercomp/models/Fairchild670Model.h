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
#include "../elements/VariMu.h"
#include "../color/TransformerSaturator.h"

#include <array>
#include <vector>

namespace supercomp::dsp {

// Fairchild 670: stereo vari-mu tube limiter (T2).
// 6 time constants, LAT/VERT matrix behavior, tube/transformer color.
class Fairchild670Model final : public ICompressorModel {
public:
    [[nodiscard]] ModelId id() const noexcept override { return ModelId::Fairchild670; }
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
    Detector detectorR_; // used for VERT (dual-mono)
    VariMu variMuL_;
    VariMu variMuR_;
    TransformerSaturator satL_;
    TransformerSaturator satR_;
    OversamplingManager os_;

    float grDb_ = 0.0f;
    float grDbR_ = 0.0f;
    float biasState_ = 0.0f;
    float biasStateR_ = 0.0f;
    float tcAttackMs_ = 10.0f;
    float tcReleaseMs_ = 300.0f;
    std::array<float, 6> tcAtkMs_{{0.2f, 0.2f, 0.4f, 0.8f, 0.2f, 0.2f}};
    std::array<float, 6> tcRelMs_{{300.0f, 800.0f, 2000.0f, 5000.0f, 2000.0f, 10000.0f}};
    float matrixLinkPct_ = 100.0f; // LAT=100, VERT=0, LAT/VERT=50
    bool msMatrix_ = false;         // VERT or LAT/VERT uses M/S encode-decode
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
