#pragma once

#include "../calibration/CalibrationProfile.h"
#include <algorithm>
#include <array>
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
        // Remote-cutoff knee shape: 1 = neutral sigmoid, >1 sharper, <1 softer/gradual.
        float cutoffShape = 1.0f;
        // HD (T3) character; unused in Standard.
        float hdBiasMs = 2.0f;      // control-bias memory (cathode/rectifier)
        float hdH5 = 0.05f;         // fifth-order tube curvature
    };

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void setCalibration(const CalibrationProfile& profile);
    void setParams(const Params& p) noexcept {
        // Rebuild the lookup only when a curve-shaping value actually changed:
        // models call this every block from the audio thread.
        const bool curveChanged = p.drive != params_.drive || p.curveMid != params_.curveMid ||
                                  p.curveKnee != params_.curveKnee || p.cutoffShape != params_.cutoffShape ||
                                  p.minGmNorm != params_.minGmNorm;
        params_ = p;
        if (curveChanged) updateCurve();
        updateRestGm();
        updateHdCoeff();
    }
    [[nodiscard]] const Params& params() const noexcept { return params_; }
    // HD enables the T3 nonlinear path; Standard is the T2 baseline.
    void setQuality(QualityMode q) noexcept {
        hd_ = (q == QualityMode::HD);
        if (hd_) updateHdCoeff();
    }

    // bias: 0..1+ control bias (more = more gain reduction). Returns processed sample.
    [[nodiscard]] float processSample(float x, float bias) noexcept;
    [[nodiscard]] float gmNorm(float bias) const noexcept;
    [[nodiscard]] float currentGain() const noexcept { return gain_; }

private:
    static constexpr int kGmSize = 1024;
    static constexpr float kGmMaxBias = 4.0f;
    [[nodiscard]] float rawGmNormFormula(float bias) const noexcept;
    [[nodiscard]] float rawGmNorm(float bias) const noexcept;
    void updateCurve() noexcept;
    void updateRestGm() noexcept;
    void updateHdCoeff() noexcept;

    std::array<float, kGmSize + 1> gmCurve_{};

    double sampleRate_ = 44100.0;
    Params params_{};
    float restGm_ = 1.0f;
    float gain_ = 1.0f;
    bool hd_ = false;
    // HD control memory: fast average + slow-release hold. The difference is a
    // release-only memory that leaves the steady operating point unchanged.
    float fastMem_ = 0.0f;
    float slowMem_ = 0.0f;
    float hdSlowCoeff_ = 0.0f;
    float hdFastCoeff_ = 0.0f;
};

} // namespace supercomp::dsp
