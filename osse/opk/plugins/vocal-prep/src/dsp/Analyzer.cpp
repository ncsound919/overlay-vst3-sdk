#include "Analyzer.h"

#include <algorithm>
#include <cmath>

namespace vocalprep
{

void Analyzer::prepare (double sampleRate) noexcept
{
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;

    for (int i = 0; i < kFftSize; ++i)
        window_[(size_t) i] = 0.5f * (1.0f - std::cos (2.0f * kPi * (float) i / (float) kFftSize));

    // Twiddle factors: exp(-2*pi*i*k / N), indexed with a stride per stage.
    for (int k = 0; k < kFftSize / 2; ++k)
    {
        const float angle   = -2.0f * kPi * (float) k / (float) kFftSize;
        twiddle_[(size_t) k] = std::complex<float> (std::cos (angle), std::sin (angle));
    }

    for (int i = 0; i < kFftSize; ++i)
    {
        int x = i, r = 0;
        for (int b = 0; b < kFftOrder; ++b)
        {
            r = (r << 1) | (x & 1);
            x >>= 1;
        }
        bitRev_[(size_t) i] = r;
    }

    auto bin = [this] (double hz)
    {
        return std::max (1, std::min (kNumBins - 1, (int) std::lround (hz * (double) kFftSize / sampleRate_)));
    };

    lowStart_  = bin (200.0);
    lowEnd_    = bin (500.0);
    highStart_ = bin (2000.0);
    highEnd_   = bin (5000.0);
    sibStart_  = bin (5000.0);
    sibEnd_    = bin (10000.0);

    lowEnd_    = std::min (kNumBins, std::max (lowStart_ + 1, lowEnd_));
    highEnd_   = std::min (kNumBins, std::max (highStart_ + 1, highEnd_));
    sibEnd_    = std::min (kNumBins, std::max (sibStart_ + 1, sibEnd_));

    tiltOctaves_ = (float) std::log2 (std::sqrt (2000.0 * 5000.0) / std::sqrt (200.0 * 500.0));

    const double hopSeconds = (double) kHopSize / sampleRate_;
    loudnessCoeff_   = (float) (1.0 - std::exp (-hopSeconds / 0.4));
    noiseRisePerHop_ = (float) (1.5 * hopSeconds);

    detector_.prepare (sampleRate_);
    staticResonance_.prepare (sampleRate_, kHopSize);
    reset ();
}

void Analyzer::reset () noexcept
{
    for (auto& v : ring_)
        v = 0.0f;
    for (auto& v : linear_)
        v = 0.0f;
    for (auto& v : magnitudeDb_)
        v = -200.0f;

    writePos_     = 0;
    hopCount_     = 0;
    hopSumSq_     = 0.0;
    hopPeak_      = 0.0f;
    hopSamples_   = 0;
    loudnessSq_   = 0.0f;
    noiseFloorDb_ = -100.0f;
    snapshot_     = AnalyzerSnapshot {};
    detector_.reset ();
    staticResonance_.reset ();
}

void Analyzer::setResonanceSettings (float sensitivityDb, float rangeLoHz, float rangeHiHz) noexcept
{
    resonanceSensDb_ = std::max (0.0f, sensitivityDb);
    resonanceLoHz_   = std::max (20.0f, rangeLoHz);
    resonanceHiHz_   = std::max (resonanceLoHz_ * 1.01f, rangeHiHz);
}

void Analyzer::analyze (const float* left, const float* right, int numSamples) noexcept
{
    if (left == nullptr || numSamples <= 0)
        return;

    for (int i = 0; i < numSamples; ++i)
    {
        const float l = left[i];
        const float r = right != nullptr ? right[i] : l;

        ring_[(size_t) writePos_] = 0.5f * (l + r);
        writePos_                = (writePos_ + 1) & (kFftSize - 1);

        hopSumSq_ += (double) l * (double) l + (double) r * (double) r;
        hopPeak_ = std::max (hopPeak_, std::max (std::fabs (l), std::fabs (r)));
        ++hopSamples_;

        if (++hopCount_ >= kHopSize)
        {
            processHop ();
            hopCount_   = 0;
            hopSumSq_   = 0.0;
            hopPeak_    = 0.0f;
            hopSamples_ = 0;
        }
    }
}

void Analyzer::processHop () noexcept
{
    // Linearise the ring, oldest sample first.
    const int start = writePos_;
    std::copy (ring_.begin() + start, ring_.end(), linear_.begin());
    std::copy (ring_.begin(), ring_.begin() + start, linear_.begin() + (kFftSize - start));

    for (int i = 0; i < kFftSize; ++i)
        spectrum_[(size_t) i] = std::complex<float> (linear_[(size_t) i] * window_[(size_t) i], 0.0f);

    for (int i = 0; i < kFftSize; ++i)
    {
        const int j = bitRev_[(size_t) i];
        if (j > i)
            std::swap (spectrum_[(size_t) i], spectrum_[(size_t) j]);
    }

    for (int size = 2, stride = kFftSize / 2; size <= kFftSize; size <<= 1, stride >>= 1)
    {
        const int half = size >> 1;
        for (int base = 0; base < kFftSize; base += size)
        {
            for (int k = 0; k < half; ++k)
            {
                const std::complex<float> tw = twiddle_[(size_t) (k * stride)];
                const std::complex<float> t  = tw * spectrum_[(size_t) (base + k + half)];

                spectrum_[(size_t) (base + k + half)] = spectrum_[(size_t) (base + k)] - t;
                spectrum_[(size_t) (base + k)] += t;
            }
        }
    }

    // Hann coherent gain is 0.5, so 4/N normalises a full-scale sine to 1.
    const float scale = 4.0f / (float) kFftSize;

    double lowPower = 0.0, highPower = 0.0, sibPower = 0.0;
    for (int k = 0; k < kNumBins; ++k)
    {
        const auto  v     = spectrum_[(size_t) k];
        const float power = v.real () * v.real () + v.imag () * v.imag ();

        magnitudeDb_[(size_t) k] = 10.0f * std::log10 (power * scale * scale + 1.0e-20f);

        if (k >= lowStart_ && k < lowEnd_)
            lowPower += (double) power;
        if (k >= highStart_ && k < highEnd_)
            highPower += (double) power;
        if (k >= sibStart_ && k < sibEnd_)
            sibPower += (double) power;
    }

    // Levels over the hop.
    const float meanSq = hopSamples_ > 0 ? (float) (hopSumSq_ / (2.0 * (double) hopSamples_)) : 0.0f;
    snapshot_.rmsDb  = std::max (-100.0f, 10.0f * std::log10 (meanSq + 1.0e-20f));
    snapshot_.peakDb = std::max (-100.0f, 20.0f * std::log10 (hopPeak_ + 1.0e-10f));
    snapshot_.crestDb = std::max (0.0f, snapshot_.peakDb - snapshot_.rmsDb);

    // ~400 ms loudness estimate and minimum-tracked floor.
    loudnessSq_ += (meanSq - loudnessSq_) * loudnessCoeff_;
    snapshot_.loudnessDb = std::max (-100.0f, 10.0f * std::log10 (loudnessSq_ + 1.0e-20f));

    if (noiseFloorDb_ < -80.0f)
        noiseFloorDb_ = snapshot_.rmsDb;
    else if (snapshot_.rmsDb < noiseFloorDb_)
        noiseFloorDb_ = snapshot_.rmsDb;
    else
        noiseFloorDb_ = std::min (snapshot_.rmsDb, noiseFloorDb_ + noiseRisePerHop_);
    snapshot_.noiseFloorDb = noiseFloorDb_;

    // Spectral tilt (dB/octave) and 5-10 kHz energy only mean something while
    // there is signal; quiet frames report neutral values.
    if (snapshot_.rmsDb > -80.0f)
    {
        if (lowPower > 1.0e-12 && highPower > 1.0e-12)
        {
            const double lowMean  = lowPower / (double) (lowEnd_ - lowStart_);
            const double highMean = highPower / (double) (highEnd_ - highStart_);
            const double tilt     = (10.0 * std::log10 (highMean) - 10.0 * std::log10 (lowMean))
                                / (double) tiltOctaves_;
            snapshot_.spectralTiltDbPerOct = (float) std::max (-30.0, std::min (30.0, tilt));
        }
        else
        {
            snapshot_.spectralTiltDbPerOct = 0.0f;
        }

        snapshot_.sibilanceDb = std::max (-100.0f, 10.0f * std::log10 ((float) sibPower * scale * scale + 1.0e-20f));
    }
    else
    {
        snapshot_.spectralTiltDbPerOct = 0.0f;
        snapshot_.sibilanceDb         = -100.0f;
    }

    // Resonance list (same hop, no lookahead).
    detector_.update (magnitudeDb_.data(), kNumBins, sampleRate_ / (double) kFftSize,
                      resonanceSensDb_, resonanceLoHz_, resonanceHiHz_);

    snapshot_.numResonances = detector_.numBands ();
    for (int i = 0; i < ResonanceDetector::kMaxBands; ++i)
        snapshot_.resonances[i] = i < snapshot_.numResonances ? detector_.band (i) : ResonanceBand {};

    // Static analyze/apply mode rides the same spectrum but keeps its own
    // fixed band set; it only accumulates while a capture is requested.
    staticResonance_.update (magnitudeDb_.data(), kNumBins, sampleRate_ / (double) kFftSize,
                             snapshot_.rmsDb, resonanceSensDb_, resonanceLoHz_, resonanceHiHz_);
}

} // namespace vocalprep
