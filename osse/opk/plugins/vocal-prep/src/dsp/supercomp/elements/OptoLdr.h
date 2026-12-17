#pragma once

#include "../calibration/CalibrationProfile.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace supercomp::dsp {

// Opto-LDR gain element with T4-style two-stage recovery and memory (T2 hybrid).
// Used by LA-2A/LA-3A/CL1B family with different calibration.
class OptoLdr {
public:
    struct Params {
        float rDark = 1.0e6f;    // ohms, no light
        float rMin = 200.0f;     // ohms, bright
        float rSeries = 10000.0f;// fixed series resistance in attenuator
        float alpha = 1.0f;      // EL->LDR sensitivity
        float gamma = 0.7f;      // EL->LDR curve exponent
        float tauPanelMs = 5.0f; // EL panel response
        float tauFastMs = 60.0f; // fast recovery
        float tauSlowMs = 2000.0f; // slow recovery base
        float kMem = 0.5f;       // memory coefficient (program dependency)
        float wFast = 0.6f;      // fast/slow blend
        float drive = 1.0f;      // sidechain drive into panel
        // HD (T3): a second, faster carrier state blended with the main LDR.
        float hdBlend = 0.15f;
        float hdTauFastMs = 5.0f;
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; updateRestGain(); updateCoeffs(); updateIllumCurve(); }
    [[nodiscard]] const Params& params() const noexcept { return params_; }
    // HD enables the T3 dual-carrier path; Standard is the T2 baseline.
    void setQuality(QualityMode q) noexcept {
        hd_ = (q == QualityMode::HD);
        if (hd_) updateHdCoeff();
    }

    // scLevel: detector/control drive (typically 0..1+). Returns gain 0..1.
    [[nodiscard]] float processSample(float scLevel) noexcept;
    [[nodiscard]] float currentGain() const noexcept { return gain_; }
    [[nodiscard]] float ldrResistance() const noexcept { return rLdr_; }

private:
    static constexpr int kIllumSize = 1024;
    static constexpr float kIllumMaxPanel = 64.0f;
    void updateRestGain() noexcept;
    void updateHdCoeff() noexcept;
    void updateCoeffs() noexcept;
    void updateIllumCurve() noexcept;
    [[nodiscard]] float illumFor(float panel) const noexcept;

    std::array<float, kIllumSize + 1> illumCurve_{};

    double sampleRate_ = 44100.0;
    Params params_{};
    float restGain_ = 1.0f;
    float panelCoeff_ = 0.0f;
    float fastCoeff_ = 0.0f;
    bool hd_ = false;
    float rHd_ = 1.0e6f;
    float hdCoeff_ = 0.0f;
    float panelI_ = 0.0f;
    float rFast_ = 1.0e6f;
    float rSlow_ = 1.0e6f;
    float exposure_ = 0.0f;
    float rLdr_ = 1.0e6f;
    float gain_ = 1.0f;
};

} // namespace supercomp::dsp
