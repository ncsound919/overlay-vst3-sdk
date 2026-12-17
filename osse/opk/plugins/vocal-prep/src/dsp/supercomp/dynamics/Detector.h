#pragma once

#include "CompressorTypes.h"

namespace supercomp::dsp {

struct DetectorConfig {
    ScDetectorMode mode = ScDetectorMode::Rms;
    float attackMs = 10.0f;
    float releaseMs = 100.0f;
    float stereoLinkPct = 100.0f; // 0 dual-mono, 100 linked
    float msBalancePct = 0.0f;    // -100 side .. +100 mid
    // RMS integration window (dbx160/API calibration key). 10 ms baseline.
    float rmsWindowMs = 10.0f;
    // Program dependency hook (opto/auto-release models can override effective release).
    float programReleaseMultiplier = 1.0f;
    // Thrust loudness-weighted prefilter amount (API 2500 Norm/Med/Loud). 0=flat, higher=more HF emphasis.
    float thrustAmount = 0.5f;
};

// Envelope detector with Peak/RMS/Thrust modes and stereo-link/MS weighting.
// RT-safe: no allocation, no locks.
class Detector {
public:
    void prepare(double sampleRate) noexcept;
    void reset() noexcept;

    // Process one stereo sample pair, return detector level in dB.
    [[nodiscard]] float processSample(float left, float right, const DetectorConfig& cfg) noexcept;

    // Process a block; writes per-sample detector dB into outDb (size >= numSamples).
    void processBlock(const float* left, const float* right, int numSamples,
                      const DetectorConfig& cfg, float* outDb) noexcept;

    [[nodiscard]] float envelopeDb() const noexcept { return envDb_; }

private:
    double sampleRate_ = 44100.0;
    float envDb_ = -100.0f;
    float rmsStateL_ = 0.0f;
    float rmsStateR_ = 0.0f;
    float thrustHpL_ = 0.0f;
    float thrustHpR_ = 0.0f;
};

} // namespace supercomp::dsp
