#pragma once
#include "../dynamics/ICompressorModel.h"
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

// SSL G Bus: VCA feedforward bus compressor (T2).
// Stepped attack/release, auto-release dual-stage, 2/4/10 ratios, stereo link.
class SslGBusModel final : public ICompressorModel {
public:
    [[nodiscard]] ModelId id() const noexcept override { return ModelId::SslGBus; }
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
    VcaGain vcaL_;
    VcaGain vcaR_;
    TransformerSaturator satL_;
    TransformerSaturator satR_;
    OversamplingManager os_;

    float grDb_ = 0.0f;
    float grFast_ = 0.0f;
    float grSlow_ = 0.0f;
    bool cachedAutoRelease_ = false;
    float autoRelFastMs_ = 100.0f;
    float autoRelSlowMs_ = 1200.0f;
    float autoRelSlowAttackMs_ = 400.0f;
    float autoRelFastLeak_ = 4.0f;
    float thresholdOffsetDb_ = 0.0f;
    float kneeOffsetDb_ = 0.0f;
    float modeRatio_ = 0.0f; // ratio bank token; 0 = use the ratio parameter
    // Documented sidechain: rectifier -> sidechain VCA (threshold) -> ratio stage -> timing.
    float rectEnv_ = 0.0f;
    float lastRectDb_ = -100.0f;
    float scVcaDb_ = 0.0f;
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
