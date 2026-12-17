#include "ChainVerifier.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "Dsp/LufsMeter.h"

namespace mixology
{
    namespace
    {
        double stereoCorrelation (const float* left, const float* right, int frames)
        {
            if (frames <= 1) return 0.0;
            double sumL = 0.0, sumR = 0.0, sumLL = 0.0, sumRR = 0.0, sumLR = 0.0;
            for (int i = 0; i < frames; ++i)
            {
                const double l = left[i];
                const double r = right[i];
                sumL += l; sumR += r;
                sumLL += l * l; sumRR += r * r; sumLR += l * r;
            }
            const double n = frames;
            const double varL = n * sumLL - sumL * sumL;
            const double varR = n * sumRR - sumR * sumR;
            const double denom = std::sqrt(std::max(0.0, varL) * std::max(0.0, varR));
            if (denom <= 1e-12) return 0.0;
            return std::clamp((n * sumLR - sumL * sumR) / denom, -1.0, 1.0);
        }

        double measureLufs (const float* left, const float* right, int frames, double sampleRate)
        {
            LufsMeter meter;
            meter.prepare(sampleRate);
            meter.processBlock(left, right, frames);
            return meter.integratedLufs();
        }
    }

    ChainVerificationResult verifyChainRender (PluginChain& chain,
                                               float* left, float* right, int frames,
                                               double sampleRate,
                                               const ChainVerificationThresholds& thresholds,
                                               int maxBlockSize,
                                               bool rollbackOnFailure)
    {
        ChainVerificationResult result;
        if (left == nullptr || right == nullptr || frames <= 0)
        {
            result.issues.push_back("no audio to render");
            return result;
        }
        if (maxBlockSize <= 0) maxBlockSize = 512;

        // Snapshot every slot so a failed verification can roll back.
        struct SavedState { std::string slotId; std::vector<std::uint8_t> state; };
        std::vector<SavedState> saved;
        for (const auto& slot : chain.slots())
        {
            SavedState entry;
            entry.slotId = slot.id;
            std::string error;
            if (chain.saveState(slot.id, &entry.state, &error))
                saved.push_back(std::move(entry));
            else
                result.issues.push_back("could not snapshot " + slot.id + ": " + error);
        }

        result.lufsBefore = measureLufs(left, right, frames, sampleRate);

        std::vector<float> blockL (static_cast<std::size_t>(maxBlockSize));
        std::vector<float> blockR (static_cast<std::size_t>(maxBlockSize));
        LufsMeter afterMeter;
        afterMeter.prepare(sampleRate);

        for (int offset = 0; offset < frames; offset += maxBlockSize)
        {
            const int chunk = std::min(maxBlockSize, frames - offset);
            std::copy(left + offset, left + offset + chunk, blockL.begin());
            std::copy(right + offset, right + offset + chunk, blockR.begin());

            float* channels[] = { blockL.data(), blockR.data() };
            opk::AudioBlock block { channels, 2, chunk };
            opk::ProcessContext context;
            chain.process(context, block, {});
            afterMeter.processBlock(blockL.data(), blockR.data(), chunk);

            std::copy(blockL.begin(), blockL.begin() + chunk, left + offset);
            std::copy(blockR.begin(), blockR.begin() + chunk, right + offset);
        }

        result.lufsAfter = afterMeter.integratedLufs();
        result.truePeakDbtpAfter = afterMeter.truePeakDb();
        result.correlationAfter = stereoCorrelation(left, right, frames);

        const double delta = result.lufsAfter - result.lufsBefore;
        if (result.truePeakDbtpAfter > thresholds.maxTruePeakDbtp)
            result.issues.push_back("true peak " + std::to_string(result.truePeakDbtpAfter) + " dBTP above the ceiling");
        if (delta < -thresholds.maxLufsDrop)
            result.issues.push_back("loudness dropped " + std::to_string(-delta) + " LU");
        if (delta > thresholds.maxLufsGain)
            result.issues.push_back("loudness rose " + std::to_string(delta) + " LU");
        if (result.correlationAfter < thresholds.minCorrelation)
            result.issues.push_back("stereo correlation " + std::to_string(result.correlationAfter) + " below the floor");

        result.ok = result.issues.empty();
        if (! result.ok && rollbackOnFailure)
        {
            result.rolledBack = ! saved.empty();
            for (const auto& entry : saved)
            {
                std::string error;
                if (! chain.loadState(entry.slotId, entry.state, &error))
                    result.rolledBack = false;
            }
        }
        return result;
    }
}
