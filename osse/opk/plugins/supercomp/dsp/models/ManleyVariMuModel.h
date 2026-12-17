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

// Manley Vari-Mu: remote-cutoff vari-mu, tube rectifier sidechain feel,
// HP SC, Comp/Limit (T2).
class ManleyVariMuModel final : public ICompressorModel {
public:
    [[nodiscard]] ModelId id() const noexcept override { return ModelId::ManleyVariMu; }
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
    VariMu variMuL_;
    VariMu variMuR_;
    TransformerSaturator satL_;
    TransformerSaturator satR_;
    OversamplingManager os_;

    float grDb_ = 0.0f;
    float rectEnv_ = 0.0f;
    bool cachedLimit_ = false;
    bool msMode_ = false;
    bool hpScOn_ = false;
    float hpScHz_ = 100.0f;
    float progLimit_ = 1.0f; // progressive limit-ratio amount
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
