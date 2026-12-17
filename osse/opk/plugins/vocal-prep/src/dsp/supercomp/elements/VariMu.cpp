#include "VariMu.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void VariMu::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    updateCurve();
    updateRestGm();
    reset();
}
void VariMu::reset() noexcept { gain_ = params_.gain0; fastMem_ = 0.0f; slowMem_ = 0.0f; }

void VariMu::setCalibration(const CalibrationProfile& profile) {
    const auto& g = profile.gainElement;
    auto get = [&](const char* k, float fb) { auto it = g.find(k); return it == g.end() ? fb : it->second; };
    params_.gain0 = get("varimu.gain0", params_.gain0);
    params_.minGmNorm = get("varimu.minGmNorm", params_.minGmNorm);
    params_.curveKnee = get("varimu.curveKnee", params_.curveKnee);
    params_.curveMid = get("varimu.curveMid", params_.curveMid);
    params_.drive = get("varimu.drive", params_.drive);
    params_.evenHarm = get("varimu.evenHarm", params_.evenHarm);
    params_.oddHarm = get("varimu.oddHarm", params_.oddHarm);
    updateRestGm();
}

void VariMu::updateCurve() noexcept {
    for (int i = 0; i <= kGmSize; ++i) {
        const float bias = kGmMaxBias * static_cast<float>(i) / static_cast<float>(kGmSize);
        gmCurve_[static_cast<size_t>(i)] = rawGmNormFormula(bias);
    }
}

void VariMu::updateRestGm() noexcept {
    restGm_ = std::max(1.0e-6f, rawGmNorm(0.0f));
}

void VariMu::updateHdCoeff() noexcept {
    const float tau = std::max(0.05f, params_.hdBiasMs) * 0.001f;
    hdSlowCoeff_ = 1.0f - std::exp(-1.0f / static_cast<float>(sampleRate_) / tau);
    hdFastCoeff_ = 1.0f - std::exp(-1.0f / static_cast<float>(sampleRate_) / 0.00005f);
}

float VariMu::rawGmNormFormula(float bias) const noexcept {
    // Remote-cutoff style: gm decreases smoothly with increasing bias.
    const float b = std::max(0.0f, bias * params_.drive);
    // Sigmoid-like normalized gm curve: 1 at low bias, approaches minGmNorm at high bias.
    const float x = (b - params_.curveMid) * params_.curveKnee;
    float s = 1.0f / (1.0f + std::exp(x * 4.0f));
    // Remote-cutoff knee shape: the 6386 curve is shaped independently of the
    // generic sigmoid so Fairchild and Manley calibrations stay distinct.
    if (std::abs(params_.cutoffShape - 1.0f) > 1.0e-6f)
        s = std::pow(std::max(s, 1.0e-6f), params_.cutoffShape);
    return std::clamp(params_.minGmNorm + (1.0f - params_.minGmNorm) * s, params_.minGmNorm, 1.0f);
}

float VariMu::rawGmNorm(float bias) const noexcept {
    const float b = std::max(0.0f, bias * params_.drive);
    const float x = std::clamp(b, 0.0f, kGmMaxBias) * (static_cast<float>(kGmSize) / kGmMaxBias);
    const int i0 = std::min(kGmSize - 1, static_cast<int>(x));
    const float frac = x - static_cast<float>(i0);
    return gmCurve_[static_cast<size_t>(i0)] +
           frac * (gmCurve_[static_cast<size_t>(i0 + 1)] - gmCurve_[static_cast<size_t>(i0)]);
}

float VariMu::gmNorm(float bias) const noexcept {
    return std::clamp(rawGmNorm(bias) / restGm_, 0.0f, 1.0f);
}

float VariMu::processSample(float x, float bias) noexcept {
    float effectiveBias = bias;
    if (hd_) {
        // T3: cathode/rectifier control memory. A fast average tracks the
        // control and a slow branch holds it on release; only their difference
        // is added back, so the steady operating point (and level) is
        // preserved while the release tail deepens.
        fastMem_ += (bias - fastMem_) * hdFastCoeff_;
        if (bias > slowMem_) slowMem_ = bias;                 // grid pulls up at once
        else slowMem_ += (bias - slowMem_) * hdSlowCoeff_;    // held by cathode/rectifier
        effectiveBias = bias + 0.5f * (slowMem_ - fastMem_);
    }
    gain_ = params_.gain0 * gmNorm(effectiveBias);
    float y = x * gain_;
    // Mild stage coloration (calibrated); keep bounded.
    const float y2 = y * y;
    y = y + params_.evenHarm * y2 - params_.oddHarm * y2 * y;
    if (hd_) y -= params_.hdH5 * y2 * y2 * y; // T3 fifth-order curvature
    return std::clamp(y, -4.0f, 4.0f);
}

} // namespace supercomp::dsp
