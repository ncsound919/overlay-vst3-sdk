#pragma once

#include "../calibration/CalibrationProfile.h"
#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

// VCA gain element (T2 hybrid) for feedforward/feedback VCA compressors.
// Applies dB-domain gain reduction with optional VCA law nonlinearity.
class VcaGain {
public:
    struct Params {
        float lawKnee = 0.0f;      // 0 = linear VCA, >0 adds mild nonlinearity
        float drive = 0.0f;        // optional saturation drive
        float asym = 0.0f;        // second-harmonic asymmetry (DC-blocked)
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; }

    // grDb: positive gain reduction in dB. Returns linear gain multiplier.
    [[nodiscard]] float gainFromGrDb(float grDb) const noexcept;
    // Process sample with gain reduction in dB.
    [[nodiscard]] float processSample(float x, float grDb) noexcept;

private:
    double sampleRate_ = 44100.0;
    Params params_{};
    float gain_ = 1.0f;
    float asymDc_ = 0.0f;
    float asymDcCoeff_ = 0.0f;
};

} // namespace supercomp::dsp
