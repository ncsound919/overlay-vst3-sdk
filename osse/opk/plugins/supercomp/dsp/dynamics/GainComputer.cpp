#include "GainComputer.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

float GainComputer::computeGrDb(float detectorDb,
                                float thresholdDb,
                                float ratio,
                                float kneeDb) noexcept {
    const float in = detectorDb;
    const float out = computeOutputDb(in, thresholdDb, ratio, kneeDb);
    return std::max(0.0f, in - out);
}

float GainComputer::computeOutputDb(float inputDb,
                                    float thresholdDb,
                                    float ratio,
                                    float kneeDb) noexcept {
    const float safeRatio = std::max(1.0f, ratio);
    const float k = std::max(0.0f, kneeDb);
    const float halfKnee = k * 0.5f;

    if (halfKnee <= 0.01f) {
        if (inputDb <= thresholdDb)
            return inputDb;
        return thresholdDb + (inputDb - thresholdDb) / safeRatio;
    }

    if (inputDb < thresholdDb - halfKnee)
        return inputDb;
    if (inputDb > thresholdDb + halfKnee)
        return thresholdDb + (inputDb - thresholdDb) / safeRatio;

    // Quadratic soft-knee transition (matches prototype baseline).
    const float diff = inputDb - thresholdDb + halfKnee;
    return inputDb + ((1.0f / safeRatio - 1.0f) * diff * diff) / (2.0f * k);
}

float GainComputer::overEasyKneeDb(float amount01) noexcept {
    const float a = std::clamp(amount01, 0.0f, 1.0f);
    // 0 => hard knee, 1 => wide OverEasy knee (calibration may override).
    return 1.0f + a * 14.0f;
}

float GainComputer::calculateAutoGainDb(const ModelParams& params,
                                        bool usesInputAsThreshold,
                                        float smoothedGrDb) noexcept {
    if (!params.autoGain || params.bypass)
        return 0.0f;

    // Estimate expected average program level around -14 dBFS.
    const float nominalProgramDb = -14.0f + (usesInputAsThreshold ? params.inputGainDb * 0.65f : 0.0f);
    const float effectiveThresh = params.thresholdDb;

    const float staticOut = computeOutputDb(nominalProgramDb, effectiveThresh, params.ratio, params.kneeDb);
    const float staticLoss = std::max(0.0f, nominalProgramDb - staticOut);

    // Blend static curve prediction (65%) + live smoothed GR compensation (35%).
    const float driveTrim = usesInputAsThreshold ? -params.inputGainDb * 0.35f : -params.inputGainDb * 0.25f;
    const float compensated = staticLoss * 0.65f + smoothedGrDb * 0.35f + driveTrim;
    const float clamped = std::clamp(compensated, -12.0f, 20.0f);
    return std::round(clamped * 100.0f) / 100.0f;
}

} // namespace supercomp::dsp
