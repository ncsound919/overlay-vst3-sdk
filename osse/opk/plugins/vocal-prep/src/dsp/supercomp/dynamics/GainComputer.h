#pragma once

#include "CompressorTypes.h"

namespace supercomp::dsp {

// Static gain computer: input detector dB -> gain reduction dB (positive).
// Used by feedforward models and as reference for feedback/element models.
class GainComputer {
public:
    [[nodiscard]] static float computeGrDb(float detectorDb,
                                           float thresholdDb,
                                           float ratio,
                                           float kneeDb) noexcept;

    // Convenience: output dB for transfer-curve tests/visualization.
    [[nodiscard]] static float computeOutputDb(float inputDb,
                                               float thresholdDb,
                                               float ratio,
                                               float kneeDb) noexcept;

    // OverEasy-style soft knee width helper (dbx): maps 0..1 amount to knee dB.
    [[nodiscard]] static float overEasyKneeDb(float amount01) noexcept;

    // Auto-gain parity with prototype TS engine (CompressorEngine.calculateAutoGainDb).
    // Blends static curve prediction (65%) + live smoothed GR (35%) with drive trim.
    [[nodiscard]] static float calculateAutoGainDb(const ModelParams& params,
                                                   bool usesInputAsThreshold,
                                                   float smoothedGrDb) noexcept;
};

} // namespace supercomp::dsp
