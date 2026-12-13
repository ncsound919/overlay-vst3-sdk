#pragma once

#include "../calibration/CalibrationProfile.h"
#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

// Vari-mu gain element (T2 hybrid): remote-cutoff tube gm curve driven by control bias.
// Used by Fairchild 670 / Manley Vari-Mu families with different calibration.
class VariMu {
public:
    struct Params {
        float gain0 = 1.0f;         // nominal gain at low bias
        float minGmNorm = 0.05f;    // floor to avoid silence/artifacts
        float curveKnee = 1.5f;     // curve shape
        float curveMid = 0.5f;      // bias midpoint
        float drive = 1.0f;         // control drive scaling
        float evenHarm = 0.02f;     // mild even-harmonic stage coloration
        float oddHarm = 0.01f;      // mild odd-harmonic stage coloration
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; }
    [[nodiscard]] const Params& params() const noexcept { return params_; }

    // bias: 0..1+ control bias (more = more gain reduction). Returns processed sample.
    [[nodiscard]] float processSample(float x, float bias) noexcept;
    [[nodiscard]] float gmNorm(float bias) const noexcept;
    [[nodiscard]] float currentGain() const noexcept { return gain_; }

private:
    double sampleRate_ = 44100.0;
    Params params_{};
    float gain_ = 1.0f;
};

} // namespace supercomp::dsp
