#include "Detector.h"

#include "../core/Decibels.h"
#include "../core/DenormalGuard.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

void Detector::prepare(double sampleRate) noexcept {
    sampleRate_ = std::max(1.0, sampleRate);
    reset();
}

void Detector::reset() noexcept {
    envDb_ = -100.0f;
    rmsStateL_ = 0.0f;
    rmsStateR_ = 0.0f;
    thrustHpL_ = 0.0f;
    thrustHpR_ = 0.0f;
}

float Detector::processSample(float left, float right, const DetectorConfig& cfg) noexcept {
    const float l = flushDenormal(left);
    const float r = flushDenormal(right);

    // Thrust prefilter: simple high-pass emphasis to reduce LF-driven compression.
    // thrustAmount (Norm/Med/Loud) controls HPF cutoff and detector blend.
    float detL = l, detR = r;
    const float thrustAmt = std::clamp(cfg.thrustAmount, 0.0f, 2.0f);
    if (cfg.mode == ScDetectorMode::Thrust) {
        const float hpHz = 20.0f + thrustAmt * 380.0f; // 20Hz (Norm~0) .. 400Hz (Loud~1) .. 780Hz (max)
        const float hpA = static_cast<float>(std::exp(-2.0 * 3.14159265358979323846 * static_cast<double>(hpHz) / sampleRate_));
        thrustHpL_ = hpA * thrustHpL_ + (1.0f - hpA) * l;
        thrustHpR_ = hpA * thrustHpR_ + (1.0f - hpA) * r;
        detL = l - thrustHpL_;
        detR = r - thrustHpR_;
    }

    // Stereo-link: 100% = linked max/avg, 0% = louder channel drives.
    const float link = std::clamp(cfg.stereoLinkPct / 100.0f, 0.0f, 1.0f);
    const float absL = std::abs(detL);
    const float absR = std::abs(detR);
    const float linkedPeak = std::max(absL, absR);
    const float dualPeak = 0.5f * (absL + absR);
    const float peakLin = linkedPeak * link + dualPeak * (1.0f - link);

    // RMS (simple one-pole mean-square). Calibratable window, 10ms baseline.
    const float rmsWindowS = std::max(0.001f, cfg.rmsWindowMs) * 0.001f;
    const float rmsTc = static_cast<float>(std::exp(-1.0 / (static_cast<double>(rmsWindowS) * sampleRate_)));
    rmsStateL_ = rmsTc * rmsStateL_ + (1.0f - rmsTc) * detL * detL;
    rmsStateR_ = rmsTc * rmsStateR_ + (1.0f - rmsTc) * detR * detR;
    const float rmsLinkedMs = std::max(rmsStateL_, rmsStateR_);
    const float rmsDualMs = 0.5f * (rmsStateL_ + rmsStateR_);
    const float rmsLin = std::sqrt(std::max(0.0f, rmsLinkedMs * link + rmsDualMs * (1.0f - link)));

    const float peakDb = linearToDb(std::max(peakLin, kMinLinear));
    const float rmsDb = linearToDb(std::max(rmsLin, kMinLinear));

    float detectorDb = rmsDb;
    if (cfg.mode == ScDetectorMode::Peak)
        detectorDb = peakDb * 0.75f + rmsDb * 0.25f;
    else if (cfg.mode == ScDetectorMode::Thrust) {
        const float t = thrustAmt;
        detectorDb = peakDb * (0.20f + 0.25f * t) + rmsDb * (0.80f - 0.25f * t) + 1.0f * t;
    }

    // M/S balance: positive favors mid, negative favors side. Simple proxy for now.
    const float msWeight = 1.0f + (std::clamp(cfg.msBalancePct, -100.0f, 100.0f) / 100.0f) * 0.15f;
    detectorDb += (msWeight - 1.0f) * 4.0f;
    detectorDb = std::clamp(detectorDb, -100.0f, 20.0f);

    const float atkMs = std::max(0.02f, cfg.attackMs);
    const float relMs = std::max(1.0f, cfg.releaseMs * std::max(0.1f, cfg.programReleaseMultiplier));
    const float atkCoeff = 1.0f - static_cast<float>(std::exp(-1.0 / (0.001 * atkMs * sampleRate_)));
    const float relCoeff = 1.0f - static_cast<float>(std::exp(-1.0 / (0.001 * relMs * sampleRate_)));

    if (detectorDb > envDb_)
        envDb_ += (detectorDb - envDb_) * atkCoeff;
    else
        envDb_ += (detectorDb - envDb_) * relCoeff;

    envDb_ = std::clamp(envDb_, -100.0f, 20.0f);
    return envDb_;
}

void Detector::processBlock(const float* left, const float* right, int numSamples,
                            const DetectorConfig& cfg, float* outDb) noexcept {
    DenormalGuard guard;
    for (int i = 0; i < numSamples; ++i)
        outDb[i] = processSample(left[i], right[i], cfg);
}

} // namespace supercomp::dsp
