#include "VcaGain.h"
#include "../core/Decibels.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void VcaGain::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    asymDcCoeff_ = 1.0f - std::exp(-1.0f / (0.02f * static_cast<float>(sampleRate_)));
    reset();
}
void VcaGain::reset() noexcept { gain_ = 1.0f; asymDc_ = 0.0f; }

void VcaGain::setCalibration(const CalibrationProfile& profile) {
    const auto& g = profile.gainElement;
    auto it = g.find("vca.lawKnee"); if (it != g.end()) params_.lawKnee = it->second;
    it = g.find("vca.drive"); if (it != g.end()) params_.drive = it->second;
    it = g.find("vca.asym"); if (it != g.end()) params_.asym = it->second;
}

float VcaGain::gainFromGrDb(float grDb) const noexcept {
    const float g = dbToLinear(-std::max(0.0f, grDb));
    if (params_.lawKnee <= 0.0f) return g;
    // Mild VCA law bend: compresses gain control slightly near unity.
    const float k = std::clamp(params_.lawKnee, 0.0f, 1.0f);
    return g * (1.0f - k) + std::sqrt(std::max(0.0f, g)) * k;
}

float VcaGain::processSample(float x, float grDb) noexcept {
    gain_ = gainFromGrDb(grDb);
    float y = x * gain_;
    if (params_.drive > 1.0e-6f) {
        const float d = 1.0f + params_.drive * 4.0f;
        y = std::tanh(y * d) / std::tanh(d);
    }
    if (params_.asym > 1.0e-9f) {
        // Second-harmonic VCA asymmetry with the DC component blocked,
        // matching the documented "mostly 2nd harmonic" SSL VCA distortion.
        const float y2 = y * y;
        asymDc_ += (y2 - asymDc_) * asymDcCoeff_;
        y += params_.asym * (y2 - asymDc_);
    }
    return y;
}

} // namespace supercomp::dsp
