#pragma once

#include "../calibration/CalibrationProfile.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace supercomp::dsp {

// 1176-style FET variable-voltage resistor gain element (T2 hybrid).
// Models control-voltage-dependent Rds attenuation with mild signal-dependent nonlinearity.
// RT-safe: no allocation/locks/IO in process.
class FetVvr {
public:
    struct Params {
        float r0 = 200000.0f;      // Quiescent Rds at vc=0 (ohms); high = near-unity at rest
        float rIn = 10000.0f;      // input/feed resistor (ohms)
        float vpEff = 1.0f;        // effective control scale
        float alpha = 12.0f;       // curve exponent (calibration fit)
        float d2 = 0.08f;          // signal-dependent Rds modulation (HD/T2 color)
        float bias = 0.0f;         // control bias offset (all-buttons interaction hook)
        float minRds = 50.0f;
        float maxRds = 500000.0f;
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; updateRestGain(); }
    [[nodiscard]] const Params& params() const noexcept { return params_; }

    // vc: control voltage / drive (0..~1 typical, higher = more attenuation in 1176 feedback sense)
    // x: input sample. Returns attenuated/nonlinear output sample.
    [[nodiscard]] float processSample(float x, float vc) noexcept;

    // Convenience: attenuation gain (0..1) for a control value, no signal dependence.
    [[nodiscard]] float attenuation(float vc) const noexcept;

private:
    [[nodiscard]] float rawAttenuation(float vc) const noexcept;
    void updateRestGain() noexcept;

    double sampleRate_ = 44100.0;
    Params params_{};
    float lastVc_ = 0.0f;
    float restGain_ = 1.0f;
};

} // namespace supercomp::dsp


