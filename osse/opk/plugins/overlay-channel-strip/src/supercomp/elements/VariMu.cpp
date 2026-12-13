#include "VariMu.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void VariMu::prepare(double sampleRate) noexcept { sampleRate_ = std::max(1.0, sampleRate); reset(); }
void VariMu::reset() noexcept { gain_ = params_.gain0; }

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
}

float VariMu::gmNorm(float bias) const noexcept {
    // Remote-cutoff style: gm decreases smoothly with increasing bias.
    const float b = std::max(0.0f, bias * params_.drive);
    // Sigmoid-like normalized gm curve: 1 at low bias, approaches minGmNorm at high bias.
    const float x = (b - params_.curveMid) * params_.curveKnee;
    const float s = 1.0f / (1.0f + std::exp(x * 4.0f));
    return std::clamp(params_.minGmNorm + (1.0f - params_.minGmNorm) * s, params_.minGmNorm, 1.0f);
}

float VariMu::processSample(float x, float bias) noexcept {
    gain_ = params_.gain0 * gmNorm(bias);
    float y = x * gain_;
    // Mild stage coloration (calibrated); keep bounded.
    const float y2 = y * y;
    y = y + params_.evenHarm * y2 - params_.oddHarm * y2 * y;
    return std::clamp(y, -4.0f, 4.0f);
}

} // namespace supercomp::dsp
