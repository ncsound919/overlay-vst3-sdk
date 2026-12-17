#pragma once

#include "../calibration/CalibrationProfile.h"
#include <algorithm>
#include <array>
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
        // HD (T3) character; unused in Standard.
        float hdMemMs = 0.03f;     // gate-junction control memory
        float hdD3 = 0.35f;        // asymmetric channel modulation
        float hdCubic = 0.10f;     // class-A output cubic softness
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; updateCurve(); updateRestGain(); }
    [[nodiscard]] const Params& params() const noexcept { return params_; }
    // HD enables the T3 nonlinear path; Standard is the T2 baseline.
    void setQuality(QualityMode q) noexcept {
        hd_ = (q == QualityMode::HD);
        if (hd_) updateHdCoeff();
    }

    // vc: control voltage / drive (0..~1 typical, higher = more attenuation in 1176 feedback sense)
    // x: input sample. Returns attenuated/nonlinear output sample.
    [[nodiscard]] float processSample(float x, float vc) noexcept;

    // Convenience: attenuation gain (0..1) for a control value, no signal dependence.
    [[nodiscard]] float attenuation(float vc) const noexcept;
    // Inverse of attenuation(): control value that yields the requested gain (0..1).
    // Monotone static-curve inversion; used by servo-style feedback control.
    [[nodiscard]] float controlForGain(float gain) const noexcept;
    // Linear gain applied by the last processSample() call.
    [[nodiscard]] float lastGain() const noexcept { return lastGain_; }

private:
    static constexpr int kCurveSize = 1024;
    [[nodiscard]] float rawAttenuation(float vc) const noexcept;
    [[nodiscard]] float curvePow(float t) const noexcept;
    void updateCurve() noexcept;
    void updateRestGain() noexcept;
    void updateHdCoeff() noexcept;

    std::array<float, kCurveSize + 1> curve_{};
    double sampleRate_ = 44100.0;
    Params params_{};
    float lastVc_ = 0.0f;
    float lastGain_ = 1.0f;
    float restGain_ = 1.0f;
    bool hd_ = false;
    float vcMem_ = 0.0f;
    float hdMemCoeff_ = 0.0f;
};

} // namespace supercomp::dsp


