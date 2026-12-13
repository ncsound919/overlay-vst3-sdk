#include "TransformerSaturator.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void TransformerSaturator::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    reset();
}

void TransformerSaturator::reset() noexcept {
    lfState_ = 0.0f;
    preState_ = 0.0f;
    deState_ = 0.0f;
}

void TransformerSaturator::setCalibration(const CalibrationProfile& profile) {
    const auto& c = profile.color;
    auto get = [&](const char* k, float fb) { auto it = c.find(k); return it == c.end() ? fb : it->second; };
    params_.drive = get("xfmr.drive", params_.drive);
    params_.even = get("xfmr.even", params_.even);
    params_.odd = get("xfmr.odd", params_.odd);
    params_.lfMemory = get("xfmr.lfMemory", params_.lfMemory);
    params_.hfTiltDbPerOct = get("xfmr.hfTiltDbPerOct", params_.hfTiltDbPerOct);
    params_.outputTrim = get("xfmr.outputTrim", params_.outputTrim);
}

float TransformerSaturator::processSample(float x) noexcept {
    const float drive = std::clamp(params_.drive, 0.1f, 20.0f);
    // Simple pre/de-emphasis (one-pole tilt proxy). Keeps phase mild and RT-safe.
    const float tilt = std::clamp(params_.hfTiltDbPerOct, -6.0f, 6.0f);
    const float a = std::clamp(0.001f * std::abs(tilt), 0.0f, 0.99f);
    preState_ += a * (x - preState_);
    const float pre = x + tilt * 0.05f * (x - preState_);

    // LF memory makes drive slightly stateful (transformer/core proxy).
    lfState_ += static_cast<float>(1.0 / sampleRate_) * (pre - lfState_) * 20.0f;
    const float driveMod = drive * (1.0f + params_.lfMemory * std::tanh(lfState_ * 2.0f));
    float d = pre * driveMod;

    // Mode shaping: Auto blends even/odd, Even emphasizes x^2, Odd emphasizes x^3, Xfmr leans even+LF.
    float even = params_.even;
    float odd = params_.odd;
    switch (mode_) {
        case SaturationMode::Even: even *= 1.5f; odd *= 0.5f; break;
        case SaturationMode::Odd:  even *= 0.5f; odd *= 1.5f; break;
        case SaturationMode::Xfmr: even *= 1.2f; odd *= 0.8f; break;
        case SaturationMode::Auto: default: break;
    }

    const float d2 = d * d;
    const float oddTerm = d - odd * d2 * d / (1.0f + d2);
    float y = std::tanh(oddTerm) + even * std::tanh(d2) * (d >= 0.0f ? 1.0f : -1.0f);
    // Normalise by the small-signal gain (derivative of tanh at 0), not tanh(drive):
    // the latter boosts the signal by up to +2.4 dB and makes the first percent of
    // drive a discontinuity instead of a gradual onset.
    y /= std::max(0.5f, driveMod);

    // De-emphasis mirror
    deState_ += a * (y - deState_);
    y = y - tilt * 0.05f * (y - deState_);
    return std::clamp(y * params_.outputTrim, -4.0f, 4.0f);
}

} // namespace supercomp::dsp
