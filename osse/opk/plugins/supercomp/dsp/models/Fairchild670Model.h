#pragma once
#include "../dynamics/ICompressorModel.h"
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
// Feedback sidechain tap, tube-rectifier CV network with 6 switched time
// constants (5/6 program-dependent), DC-threshold knee shaping, LAT/VERT
// matrix behavior and tube/transformer color.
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

    // Sidechain CV network state per channel: main (R_T*C_T) branch plus the
    // C_U/C_V hold branches that make positions 5/6 program dependent.
    struct CvState {
        float main = 0.0f;
        float memU = 0.0f; // C_U hold memory (positions 5/6)
        float memV = 0.0f; // C_V hold memory (position 6)
        void reset() noexcept { main = memU = memV = 0.0f; }
    };

    ProcessSpec spec_{};
    ModelParams params_{};
    CalibrationProfile cal_{};
    VariMu variMuL_;
    VariMu variMuR_;
    TransformerSaturator satL_;
    TransformerSaturator satR_;
    OversamplingManager os_;

    float grDb_ = 0.0f;
    float grDbR_ = 0.0f;
    float biasState_ = 0.0f;
    float biasStateR_ = 0.0f;
    // Feedback tap: previous post-gain-cell output (documented 670 topology).
    float fbTapL_ = 0.0f;
    float fbTapR_ = 0.0f;
    CvState cvL_{};
    CvState cvR_{};
    int cachedTcIdx_ = 1;
    float dcKneeNorm_ = 0.55f;      // DC threshold -> knee softness (1 = softest)
    float scDrive_ = 1.0f;          // sidechain CV drive calibration
    std::array<float, 6> tcAtkMs_{{0.2f, 0.2f, 0.4f, 0.4f, 0.4f, 0.2f}};
    std::array<float, 6> tcRelMs_{{300.0f, 800.0f, 2000.0f, 5000.0f, 2000.0f, 10000.0f}};
    float matrixLinkPct_ = 100.0f; // LAT=100, VERT=0, LAT/VERT=50
    bool msMatrix_ = false;         // VERT or LAT/VERT uses M/S encode-decode
    SmoothedParam inputSmooth_, outputSmooth_, mixSmooth_;
    SidechainFilter scFilter_;   // input/listen tap (base rate)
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
