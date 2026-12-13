#pragma once

#include "../calibration/CalibrationProfile.h"
#include <algorithm>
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
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; }
    [[nodiscard]] const Params& params() const noexcept { return params_; }

    // scLevel: detector/control drive (typically 0..1+). Returns gain 0..1.
    [[nodiscard]] float processSample(float scLevel) noexcept;
    [[nodiscard]] float currentGain() const noexcept { return gain_; }
    [[nodiscard]] float ldrResistance() const noexcept { return rLdr_; }

private:
    double sampleRate_ = 44100.0;
    Params params_{};
    float panelI_ = 0.0f;
    float rFast_ = 1.0e6f;
    float rSlow_ = 1.0e6f;
    float exposure_ = 0.0f;
    float rLdr_ = 1.0e6f;
    float gain_ = 1.0f;
};

} // namespace supercomp::dsp
