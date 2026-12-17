#pragma once

#include "../calibration/CalibrationProfile.h"
#include "../dynamics/CompressorTypes.h"
#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

// T2 transformer/saturator stage (calibration-driven).
// Eco: static waveshaper + pre/de-emphasis. Standard: dynamic waveshaper with LF state.
// HD hook is exposed via quality/mode but uses same safe core until JA-lite lands.
class TransformerSaturator {
public:
    struct Params {
        float drive = 1.0f;          // 1..10 typical
        float even = 0.05f;          // even harmonic amount
        float odd = 0.1f;            // odd harmonic amount
        float lfMemory = 0.02f;      // LF state contribution (transformer core memory proxy)
        float hfTiltDbPerOct = 0.0f; // pre/de-emphasis tilt (simplified)
        float outputTrim = 1.0f;
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept { params_ = p; }
    void setMode(SaturationMode mode) noexcept { mode_ = mode; }

    [[nodiscard]] float processSample(float x) noexcept;

private:
    double sampleRate_ = 44100.0;
    Params params_{};
    SaturationMode mode_ = SaturationMode::Auto;
    float lfState_ = 0.0f;
    float preState_ = 0.0f;
    float deState_ = 0.0f;
};

} // namespace supercomp::dsp
