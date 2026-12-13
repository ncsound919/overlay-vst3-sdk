#include "MixConsole.h"

#include <algorithm>

#include "../Dsp/DspUtil.h"

namespace mixology
{
    void sumTracksWithMuteSolo (const MixTrackState* states,
                                const float* const* monoInputs,
                                int count,
                                float* outL, float* outR, int numSamples,
                                double subBusGainDb) noexcept
    {
        for (int i = 0; i < numSamples; ++i)
        {
            outL[i] = 0.0f;
            outR[i] = 0.0f;
        }

        bool anySoloed = false;
        for (int t = 0; t < count; ++t)
            anySoloed = anySoloed || states[t].soloed;

        const double subBusLinear = dbToLinear (subBusGainDb);

        for (int t = 0; t < count; ++t)
        {
            const auto& state = states[t];
            const float* samples = monoInputs[t];
            const bool audible = anySoloed ? state.soloed : ! state.muted;
            if (! audible || samples == nullptr)
                continue;

            const double trackGain = dbToLinear (state.gainDb);
            const double busScale = state.toSubBusA ? subBusLinear : 1.0;
            double gainL = 0.0, gainR = 0.0;
            constantPowerPan (state.pan, gainL, gainR);
            const double totalL = trackGain * busScale * gainL;
            const double totalR = trackGain * busScale * gainR;

            for (int i = 0; i < numSamples; ++i)
            {
                const double s = static_cast<double> (samples[i]);
                outL[i] = static_cast<float> (sanitizeSample (outL[i] + s * totalL));
                outR[i] = static_cast<float> (sanitizeSample (outR[i] + s * totalR));
            }
        }
    }

    void MixConsole::prepare (int maxTracks)
    {
        tracks_.assign (static_cast<size_t> (std::max (1, maxTracks)), MixTrackState {});
        inputScratch_.assign (tracks_.size(), nullptr);
        trackCount_ = 0;
    }

    void MixConsole::reset() noexcept
    {
        for (auto& t : tracks_)
            t = MixTrackState {};
        trackCount_ = 0;
    }

    void MixConsole::setTrack (int index, const MixTrackState& state) noexcept
    {
        if (index < 0 || index >= static_cast<int> (tracks_.size()))
            return;
        tracks_[static_cast<size_t> (index)] = state;
        trackCount_ = std::max (trackCount_, index + 1);
    }

    const MixTrackState* MixConsole::track (int index) const noexcept
    {
        if (index < 0 || index >= static_cast<int> (tracks_.size()))
            return nullptr;
        return &tracks_[static_cast<size_t> (index)];
    }

    void MixConsole::sumInto (const std::vector<const float*>& monoInputs,
                              float* outL, float* outR, int numSamples) noexcept
    {
        for (int i = 0; i < trackCount_ && i < static_cast<int> (inputScratch_.size()); ++i)
            inputScratch_[static_cast<size_t> (i)] = i < static_cast<int> (monoInputs.size())
                                                         ? monoInputs[static_cast<size_t> (i)] : nullptr;

        sumTracksWithMuteSolo (tracks_.data(), inputScratch_.data(), trackCount_,
                               outL, outR, numSamples, subBusGainDb);
    }
}
