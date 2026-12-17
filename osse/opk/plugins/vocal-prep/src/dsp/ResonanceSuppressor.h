#pragma once

#include <array>

#include "Biquad.h"
#include "ResonanceDetector.h"

namespace vocalprep
{

// Twelve narrow peaking cuts driven by the resonance detector.
//
// setBands() is called once per analysis hop with the detector's active
// bands; process() runs the audio continuously. Per-band gains follow
// attack/release ballistics derived from ResSpeed, coefficients are only
// recomputed when a gain moves by more than 0.05 dB, and bands at zero gain
// are skipped entirely, so a disabled or mixed-out suppressor is
// bit-transparent. Zero latency: detector and audio stay on the same block,
// there is no lookahead.
class ResonanceSuppressor
{
public:
    static constexpr int kMaxBands     = ResonanceDetector::kMaxBands;
    static constexpr int kControlBlock = 32;

    void prepare (double sampleRate) noexcept;
    void reset () noexcept;

    // bands: the detector's active list. depthDb: max cut per band.
    // sensitivityDb: excess before a band acts. sharpness: filter Q.
    // speedPercent / mixPercent: 0..100.
    void setBands (const ResonanceBand* bands, int numBands,
                   float depthDb, float sensitivityDb, float sharpness,
                   float speedPercent, float mixPercent) noexcept;

    void process (float* left, float* right, int numSamples) noexcept;

    // Telemetry over the 12 stable slots (inactive slots report zero cut).
    int   numBands () const noexcept;
    float bandFreqHz (int slot) const noexcept;
    float bandReductionDb (int slot) const noexcept;

private:
    struct Band
    {
        Biquad filterL, filterR;
        float  freqHz        = 0.0f;
        float  targetGainDb  = 0.0f;
        float  currentGainDb = 0.0f;
        float  appliedGainDb = 0.0f;
        float  q             = 0.0f; // measured per-band Q; 0 = use the global one
    };

    void tickControls (int numSamples) noexcept;

    std::array<Band, kMaxBands> bands_ {};
    double sampleRate_     = 48000.0;
    float  attackSamples_  = 480.0f;
    float  releaseSamples_ = 4800.0f;
    float  sharpness_      = 6.0f;
};

} // namespace vocalprep
