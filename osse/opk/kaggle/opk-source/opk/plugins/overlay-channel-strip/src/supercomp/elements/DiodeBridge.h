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
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; }
    [[nodiscard]] const Params& params() const noexcept { return params_; }

    // ic: control current (A-ish, normalized). x: input sample.
    [[nodiscard]] float processSample(float x, float ic) noexcept;
    [[nodiscard]] float attenuation(float ic) const noexcept;

private:
    double sampleRate_ = 44100.0;
    Params params_{};
    float lastIc_ = 1.0e-3f;
};

} // namespace supercomp::dsp
