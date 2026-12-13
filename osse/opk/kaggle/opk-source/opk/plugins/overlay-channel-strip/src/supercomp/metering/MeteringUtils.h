#pragma once

#include "../core/Decibels.h"
#include "../dynamics/CompressorTypes.h"

#include <cmath>

namespace supercomp::dsp {

inline void populateStereoImageMeters(MeteringFrame& meters,
                                      const float* left,
                                      const float* right,
                                      int numSamples) noexcept {
    if (left == nullptr || numSamples <= 0) return;
    if (right == nullptr) {
        double sum = 0.0;
        for (int i = 0; i < numSamples; ++i) { const double v = left[i]; sum += v * v; }
        const float rms = static_cast<float>(std::sqrt(sum / static_cast<double>(numSamples)));
        meters.midLevelDb = linearToDb(rms);
        meters.sideLevelDb = -100.0f;
        return;
    }
    double sumM = 0.0;
    double sumS = 0.0;
    for (int i = 0; i < numSamples; ++i) {
        const double l = left[i];
        const double r = right[i];
        const double m = 0.5 * (l + r);
        const double s = 0.5 * (l - r);
        sumM += m * m;
        sumS += s * s;
    }
    const double invN = 1.0 / static_cast<double>(numSamples);
    meters.midLevelDb = linearToDb(static_cast<float>(std::sqrt(sumM * invN)));
    meters.sideLevelDb = linearToDb(static_cast<float>(std::sqrt(sumS * invN)));
}

} // namespace supercomp::dsp
