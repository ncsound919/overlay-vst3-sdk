#pragma once

#include "../calibration/CalibrationProfile.h"
#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

// Diode-bridge gain element (T2 hybrid) for Neve 33609-style feedback topology.
// Control current Ic sets effective diode resistance; signal passes through bridge attenuator.
class DiodeBridge {
public:
    struct Params {
        float rd0 = 26.0f;      // ohm*mA reference (nVt/I scale)
        float nVt = 26.0e-3f;   // thermal voltage factor (V)
        float rSeries = 1000.0f; // series resistance around bridge
        float iMin = 1.0e-5f;    // minimum control current (A)
        float nl = 0.02f;        // signal-dependent resistance modulation
        float balance = 0.0f;    // even-harmonic asymmetry (-1..1)
        float restIc = 1.0e-4f;  // quiescent control current for unity rest gain
        // HD (T3) character; unused in Standard.
        float hdIcMs = 0.05f;    // diode junction charge memory
        float hdCubic = 2.0f;    // signal-dependent bridge nonlinearity
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; updateRestGain(); }
    [[nodiscard]] const Params& params() const noexcept { return params_; }
    // HD enables the T3 nonlinear path; Standard is the T2 baseline.
    void setQuality(QualityMode q) noexcept { hd_ = (q == QualityMode::HD); }

    // ic: control current (A-ish, normalized). x: input sample.
    [[nodiscard]] float processSample(float x, float ic) noexcept;
    [[nodiscard]] float attenuation(float ic) const noexcept;
    // Linear gain applied by the last processSample() call (includes insertion loss).
    [[nodiscard]] float lastGain() const noexcept { return lastGain_; }
    // Quiescent insertion gain; callers compensate it outside the feedback loop.
    [[nodiscard]] float restGain() const noexcept { return restGain_; }

private:
    void updateRestGain() noexcept;
    void updateHdCoeff() noexcept;

    double sampleRate_ = 44100.0;
    Params params_{};
    float lastIc_ = 1.0e-3f;
    float lastGain_ = 1.0f;
    float restGain_ = 1.0f;
    bool hd_ = false;
    float icMem_ = 0.0f;
    float hdIcCoeff_ = 0.0f;
};

} // namespace supercomp::dsp
