#pragma once

#include <array>
#include <complex>
#include <type_traits>

#include "ResonanceDetector.h"
#include "StaticResonance.h"

namespace vocalprep
{

// One analysis hop of the input, as a plain-old-data snapshot. Fixed arrays
// only: Step 7 hands this across threads without allocating, so it must stay
// trivially copyable.
struct AnalyzerSnapshot
{
    float rmsDb              = -100.0f;
    float peakDb             = -100.0f;
    float crestDb            = 0.0f;
    float loudnessDb         = -100.0f; // ~400 ms RMS estimate, not LUFS
    float noiseFloorDb       = -100.0f; // minimum-tracked
    float spectralTiltDbPerOct = 0.0f;
    float sibilanceDb        = -100.0f; // 5-10 kHz energy
    int   numResonances      = 0;
    ResonanceBand resonances[ResonanceDetector::kMaxBands] {};
};

static_assert (std::is_trivially_copyable<AnalyzerSnapshot>::value,
               "AnalyzerSnapshot must stay POD for the lock-free hand-off");

// Allocation-free analysis core: buffers stereo audio to a 512-sample hop,
// runs a 2048-point Hann FFT and updates the snapshot (levels, floor, tilt,
// sibilance, resonance list). The audio thread calls analyze(); nothing in it
// allocates, locks or blocks.
class Analyzer
{
public:
    static constexpr int kFftOrder = 11;
    static constexpr int kFftSize  = 1 << kFftOrder;
    static constexpr int kHopSize  = 512;
    static constexpr int kNumBins  = kFftSize / 2 + 1;

    void prepare (double sampleRate) noexcept;
    void reset () noexcept;

    // Accepts any block size; right may be nullptr for mono.
    void analyze (const float* left, const float* right, int numSamples) noexcept;

    AnalyzerSnapshot snapshot () const noexcept { return snapshot_; }

    // Parameter-driven detector settings (resonance range and sensitivity).
    void setResonanceSettings (float sensitivityDb, float rangeLoHz, float rangeHiHz) noexcept;

    // Static analyze/apply mode: a separate fixed band set from the live
    // detector list. Capture averages up to 4 s of frames above -50 dBFS.
    void    startStaticCapture () noexcept { staticResonance_.startCapture (); }
    void    stopStaticCapture () noexcept { staticResonance_.stopCapture (); }
    bool    isStaticCapturing () const noexcept { return staticResonance_.isCapturing (); }
    float   staticProgress () const noexcept { return staticResonance_.progress (); }
    void    applyStaticBands () noexcept { staticResonance_.applyAnalyzed (); }
    void    clearStaticBands () noexcept { staticResonance_.clearHeld (); }
    int     numHeldBands () const noexcept { return staticResonance_.numHeld (); }
    StaticBand heldBand (int index) const noexcept { return staticResonance_.heldBand (index); }
    int     fetchHeldBands (StaticBand* dest, int maxBands) noexcept
    {
        return staticResonance_.fetchHeldBands (dest, maxBands);
    }
    void setHeldBands (const StaticBand* bands, int numBands) noexcept
    {
        staticResonance_.setHeld (bands, numBands);
    }

private:
    void processHop () noexcept;

    static constexpr float kPi = 3.14159265358979323846f;

    double sampleRate_ = 48000.0;

    std::array<float, kFftSize>                 window_ {};
    std::array<float, kFftSize>                 ring_ {};
    std::array<float, kFftSize>                 linear_ {};
    std::array<std::complex<float>, kFftSize>   spectrum_ {};
    std::array<std::complex<float>, kFftSize / 2> twiddle_ {};
    std::array<int, kFftSize>                   bitRev_ {};
    std::array<float, kNumBins>                 magnitudeDb_ {};

    int writePos_ = 0;
    int hopCount_ = 0;

    // Per-hop accumulators (two channels; a mono block counts its one
    // channel twice so the mean-square stays per-channel).
    double hopSumSq_   = 0.0;
    float  hopPeak_    = 0.0f;
    int    hopSamples_ = 0;

    float loudnessSq_     = 0.0f;
    float loudnessCoeff_  = 0.0f;
    float noiseRisePerHop_ = 0.02f;
    float noiseFloorDb_   = -100.0f;

    int   lowStart_ = 0, lowEnd_ = 0;
    int   highStart_ = 0, highEnd_ = 0;
    int   sibStart_ = 0, sibEnd_ = 0;
    float tiltOctaves_ = 3.321928f;

    AnalyzerSnapshot  snapshot_ {};
    ResonanceDetector detector_;
    StaticResonance   staticResonance_;

    float resonanceSensDb_ = 6.0f;
    float resonanceLoHz_   = 200.0f;
    float resonanceHiHz_   = 12000.0f;
};

} // namespace vocalprep
