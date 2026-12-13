#pragma once
#include <algorithm>
#include <cmath>

// Clean-room OPM-style envelope rate reference (no Nuked-OPM/ymfm code).
// Generated/validated by tools/fm_rate_reference.py and docs/circuit-tests/fm_rate_table.csv.
// Higher rate = faster. AR/D1R/D2R use 0..31; RR uses 0..15.
namespace fmrate {

enum class Kind { Attack, D1, D2, Release };

constexpr double baseSeconds(Kind k) {
    switch (k) {
        case Kind::Attack:  return 8.0;
        case Kind::D1:      return 12.0;
        case Kind::D2:      return 24.0;
        case Kind::Release: return 10.0;
    }
    return 8.0;
}

constexpr int maxRate(Kind k) { return k == Kind::Release ? 15 : 31; }

inline double seconds(int rate, Kind k) {
    const int rmax = maxRate(k);
    rate = std::clamp(rate, 0, rmax);
    if (rate == 0) return baseSeconds(k);
    const double t = (double)rate / (double)rmax;
    const double base = baseSeconds(k);
    return base * std::pow(0.002 / base, t); // 2 ms floor at max rate
}

inline double perSampleIncrement(int rate, Kind k, double sampleRate) {
    const double s = std::max(0.002, seconds(rate, k));
    return 1.0 / (s * std::max(8000.0, sampleRate));
}

// Key scaling: higher notes speed up envelopes; ks 0..3.
inline int scaleRate(int rate, int note, int ks, Kind k) {
    const double offset = (std::max(0, note - 21) / 87.0) * (std::clamp(ks, 0, 3) / 3.0) * 6.0;
    return std::clamp((int)std::lround((double)rate + offset), 0, maxRate(k));
}

} // namespace fmrate
