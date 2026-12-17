#pragma once

#include <string>
#include <vector>

#include "PluginChain.h"

namespace mixology
{
    struct ChainVerificationThresholds
    {
        double maxTruePeakDbtp { -0.8 };
        /// The chain may not make the mix quieter by more than this many LU.
        double maxLufsDrop { 2.0 };
        /// Guard against runaway gain.
        double maxLufsGain { 12.0 };
        double minCorrelation { 0.0 };
    };

    struct ChainVerificationResult
    {
        bool ok { false };
        bool rolledBack { false };
        double lufsBefore { -70.0 };
        double lufsAfter { -70.0 };
        double truePeakDbtpAfter { -140.0 };
        double correlationAfter { 0.0 };
        std::vector<std::string> issues;
    };

    /// Render stereo audio through the chain in chunks, measure loudness, true
    /// peak and stereo correlation before/after, and restore every slot's state
    /// when a threshold is violated (closed loop: render -> measure -> rollback).
    /// `left`/`right` are modified in place by the render.
    ChainVerificationResult verifyChainRender (PluginChain& chain,
                                               float* left, float* right, int frames,
                                               double sampleRate,
                                               const ChainVerificationThresholds& thresholds = {},
                                               int maxBlockSize = 512,
                                               bool rollbackOnFailure = true);
}
