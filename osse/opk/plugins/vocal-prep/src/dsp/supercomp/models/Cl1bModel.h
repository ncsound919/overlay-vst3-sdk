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
#include "../elements/OptoLdr.h"
#include "../color/TransformerSaturator.h"

#include <array>
#include <vector>

namespace supercomp::dsp {

// CL1B: all-tube opto compressor (T2).
// Fixed/Manual/Fix-Man timing network behavior with tube/transformer coloration.
class Cl1bModel final : public ICompressorModel {
public:
    [[nodiscard]] ModelId id() const noexcept override { return ModelId::Cl1b; }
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
    OptoLdr optoL_;
    OptoLdr optoR_;
    TransformerSaturator satL_;
    TransformerSaturator satR_;
    OversamplingManager os_;

    float grDb_ = 0.0f;
    float manualWeight_ = 1.0f;
    float fixedWeight_ = 0.0f;
    float fixedAtkMs_ = 1.0f;
    float fixedRelMs_ = 50.0f;
    float fixManManualWt_ = 0.5f;
    float fixManFixedWt_ = 0.5f;
    bool cachedFixMan_ = false;
    float fixManSinceActiveMs_ = 1.0e6f;
    SmoothedParam inputSmooth_, outputSmooth_, mixSmooth_;
    SidechainFilter scFilter_;    // base-rate: listen/audition path
    SidechainFilter scFilterOs_;  // OS-rate: true feedback detector tap
    LookaheadDelay lookahead_;
    std::vector<float> scL_, scR_;
    float prevOptoGainL_ = 1.0f;
    float prevOptoGainR_ = 1.0f;

    std::array<std::vector<float>, 2> dryBuf_{};
    std::array<std::vector<float>, 2> procBuf_{};
    std::array<std::vector<float>, 2> wetBase_{};
    std::array<std::vector<float>, 2> dryDelay_{};
    std::array<int, 2> dryDelayPos_{{0, 0}};
};

} // namespace supercomp::dsp
