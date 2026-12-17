#pragma once

#include <array>
#include <cstddef>

namespace vocalprep
{

// One tracked resonance: where it sits, how far it stands above the local
// spectral envelope, and whether it survived the hysteresis window.
struct ResonanceBand
{
    float freqHz   = 0.0f;
    float excessDb = 0.0f;
    bool  active   = false;
    float q        = 0.0f; // measured width; 0 = fall back to the global Q
};

// Tracks narrow spectral peaks in a magnitude spectrum.
//
// The analyzer feeds one dB magnitude spectrum per hop (FFT 2048 / hop 512).
// The detector folds it onto a 1/12-octave log-frequency grid and compares
// every band with the median of its +/-1 octave neighbours, so the baseline
// follows the broad spectral envelope and only narrow excesses survive. Up to
// 12 peaks that stand more than the sensitivity above that envelope are
// tracked. A peak must survive ~200 ms before it is reported and is held
// ~200 ms after it disappears, so a single noisy frame never produces a band.
//
// The class owns no FFT and does not touch audio: it is pure spectral logic,
// which keeps it testable with synthetic spectra and reusable at any hop rate.
class ResonanceDetector
{
public:
    static constexpr int kMaxBands = 12;

    void prepare (double sampleRate) noexcept;
    void reset () noexcept;

    // magnitudeDb: one-sided magnitude spectrum in dB (bins 0..numBins-1),
    // binHz: bin spacing. Call once per hop.
    void update (const float* magnitudeDb, int numBins, double binHz,
                 float sensitivityDb, float rangeLoHz, float rangeHiHz) noexcept;

    int numBands () const noexcept { return numActive_; }
    const ResonanceBand& band (int index) const noexcept
    {
        return packed_[static_cast<std::size_t>(index % kMaxBands)];
    }

private:
    static constexpr int kMaxTableBands = 128;
    static constexpr int kMedianRadius  = 12; // +/-1 octave at 1/12-octave spacing

    struct Slot
    {
        float freqHz   = 0.0f;
        float excessDb = 0.0f;
        int   hits     = 0;
        int   hold     = 0;
        bool  active   = false;
        float q        = 0.0f;
    };

    struct Candidate
    {
        float freqHz   = 0.0f;
        float excessDb = 0.0f;
        float q        = 0.0f;
    };

    void mapBins (double binHz, int numBins) noexcept;
    void track (const Candidate* candidates, int numCandidates) noexcept;

    double sampleRate_ = 48000.0;
    double binHz_      = 0.0;
    int    numBins_    = 0;
    int    tableBands_ = 0;

    std::array<float, kMaxTableBands> centreHz_ {};
    std::array<int, kMaxTableBands>   binStart_ {};
    std::array<int, kMaxTableBands>   binEnd_ {};
    std::array<float, kMaxTableBands> levelDb_ {};
    std::array<float, kMaxTableBands> envelopeDb_ {};
    std::array<float, kMaxTableBands> deviationDb_ {};

    std::array<Slot, kMaxBands>          slots_ {};
    std::array<ResonanceBand, kMaxBands> packed_ {};

    int numActive_     = 0;
    int attackFrames_  = 19;
    int releaseFrames_ = 19;
};

} // namespace vocalprep
