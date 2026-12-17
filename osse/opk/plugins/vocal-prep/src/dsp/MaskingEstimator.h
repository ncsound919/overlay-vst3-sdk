#pragma once
// Psychoacoustic masking estimate over the 32 log bands of SpectrumTap.
//
// The Bark mapping, Schroeder spreading function and 12 dB threshold offset
// follow Supa-Level's BarkModel / MaskingModel (E:/VST PLUGINS/Supa-Level,
// Source/Dsp), re-expressed without its FFT: the tap already hands us
// log-spaced band levels, so we only need the band -> Bark fold and the
// spreading matrix.

#include <algorithm>
#include <array>
#include <cmath>

namespace vocalprep {

class MaskingEstimator {
  public:
    static constexpr int kNumBands = 32;
    static constexpr int kBarkBands = 24;
    static constexpr double kThresholdOffsetDb = 12.0;

    void prepare(double lowestHz, double highestHz) {
        const double lo = std::max(20.0, lowestHz);
        const double hi = std::max(lo * 1.5, highestHz);
        for (int band = 0; band < kNumBands; ++band) {
            const double t = (static_cast<double>(band) + 0.5) / static_cast<double>(kNumBands);
            const double hz = lo * std::pow(hi / lo, t);
            const double bark = barkOf(hz);
            const double whole = std::floor(bark);
            barkLo_[static_cast<std::size_t>(band)] = std::clamp(static_cast<int>(whole), 0, kBarkBands - 1);
            barkHi_[static_cast<std::size_t>(band)] = std::clamp(static_cast<int>(whole) + 1, 0, kBarkBands - 1);
            barkMix_[static_cast<std::size_t>(band)] = static_cast<float>(bark - whole);
        }
        for (int masker = 0; masker < kBarkBands; ++masker) {
            for (int target = 0; target < kBarkBands; ++target) {
                spread_[static_cast<std::size_t>(masker)][static_cast<std::size_t>(target)] =
                    std::pow(10.0, spreadDb(masker, target) / 10.0);
            }
        }
        thresholdBark_.fill(-120.0);
        threshold_.fill(-90.0f);
        noiseFloor_ = -90.0f;
    }

    void compute(const float* bandDb) {
        std::array<double, kBarkBands> barkPower{};
        for (int band = 0; band < kNumBands; ++band) {
            const auto b = static_cast<std::size_t>(band);
            const double power = std::pow(10.0, static_cast<double>(bandDb[b]) / 10.0);
            barkPower[static_cast<std::size_t>(barkLo_[b])] += power * (1.0 - barkMix_[b]);
            barkPower[static_cast<std::size_t>(barkHi_[b])] += power * barkMix_[b];
        }

        for (int target = 0; target < kBarkBands; ++target) {
            double masked = 0.0;
            for (int masker = 0; masker < kBarkBands; ++masker) {
                masked += barkPower[static_cast<std::size_t>(masker)] *
                          spread_[static_cast<std::size_t>(masker)][static_cast<std::size_t>(target)];
            }
            thresholdBark_[static_cast<std::size_t>(target)] =
                10.0 * std::log10(std::max(masked, 1.0e-20)) - kThresholdOffsetDb;
        }

        for (int band = 0; band < kNumBands; ++band) {
            const auto b = static_cast<std::size_t>(band);
            const double threshold =
                thresholdBark_[static_cast<std::size_t>(barkLo_[b])] * (1.0 - barkMix_[b]) +
                thresholdBark_[static_cast<std::size_t>(barkHi_[b])] * barkMix_[b];
            threshold_[b] = static_cast<float>(threshold);
        }

        // Broadband floor: lower quartile of the per-band thresholds, which
        // ignores the handful of bands a voice is masking.
        std::array<float, kNumBands> sorted = threshold_;
        std::sort(sorted.begin(), sorted.end());
        noiseFloor_ = sorted[static_cast<std::size_t>(kNumBands / 4)];
    }

    float thresholdDb(int band) const {
        return threshold_[static_cast<std::size_t>(std::clamp(band, 0, kNumBands - 1))];
    }

    float noiseFloorDb() const { return noiseFloor_; }

  private:
    static double barkOf(double hz) {
        return 13.0 * std::atan(0.00076 * hz) + 3.5 * std::atan((hz / 7500.0) * (hz / 7500.0));
    }

    static double spreadDb(int masker, int target) {
        const double dz = static_cast<double>(target - masker) + 0.474;
        return 15.81 + 7.5 * dz - 17.5 * std::sqrt(1.0 + dz * dz);
    }

    std::array<int, kNumBands> barkLo_{};
    std::array<int, kNumBands> barkHi_{};
    std::array<float, kNumBands> barkMix_{};
    std::array<std::array<double, kBarkBands>, kBarkBands> spread_{};
    std::array<double, kBarkBands> thresholdBark_{};
    std::array<float, kNumBands> threshold_{};
    float noiseFloor_ = -90.0f;
};

} // namespace vocalprep
