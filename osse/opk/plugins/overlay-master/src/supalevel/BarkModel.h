#pragma once

#include <vector>

#include "Fft.h"

namespace supalevel::dsp
{
    /// 24-band Bark scale: Hz->band mapping, the Schroeder spreading matrix
    /// (stored as linear power gains), the band-centre log-frequency
    /// interpolation used by the trim lane, and the equal-loudness
    /// (perception) weight tables.
    class BarkModel
    {
    public:
        void prepare (double sampleRate);

        int numBands() const noexcept { return kNumBands; }
        int numBins() const noexcept { return kNumBins; }

        const int* binToBand() const noexcept { return binToBand_.data(); }
        const double* bandCentres() const noexcept { return centres_.data(); }

        /// Linear power gain for spreading band m's energy into band t.
        double spreadGain (int m, int t) const noexcept { return spreadLin_[static_cast<size_t> (m * kNumBands + t)]; }

        /// Trim-lane bin interpolation (log-f linear blend between band centres).
        int trimBinA (int k) const noexcept { return trimBinA_[static_cast<size_t> (k)]; }
        int trimBinB (int k) const noexcept { return trimBinB_[static_cast<size_t> (k)]; }
        double trimBinW (int k) const noexcept { return trimBinW_[static_cast<size_t> (k)]; }

        /// Equal-loudness weight (dB) for a band, morphed between the quiet and
        /// loud contours by `adaptT` in [0, 1] (smoothstep applied by caller).
        double perceptWeightDb (int band, double adaptT) const noexcept
        {
            return perceptQuiet_[static_cast<size_t> (band)]
                 + adaptT * (perceptLoud_[static_cast<size_t> (band)] - perceptQuiet_[static_cast<size_t> (band)]);
        }

        double bandCentreHz (int band) const noexcept { return centres_[static_cast<size_t> (band)]; }
        double barkEdgeHz (int i) const noexcept;   // 0..24

        static constexpr double kAdaptLoDb = -45.0;
        static constexpr double kAdaptHiDb = -10.0;

    private:
        std::vector<int> binToBand_;
        std::vector<int> trimBinA_, trimBinB_;
        std::vector<double> trimBinW_;
        std::vector<double> centres_;
        std::vector<double> spreadLin_;
        std::vector<double> perceptQuiet_;   // 24
        std::vector<double> perceptLoud_;    // 24
    };
}
