#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace mixology
{
    struct MixTrackState
    {
        std::string id;
        double gainDb { 0.0 };
        double pan { 0.0 };       // -1 (left) .. +1 (right)
        bool muted { false };
        bool soloed { false };
        bool toSubBusA { false };
    };

    /// Sums mono tracks into a stereo master with strict mute/solo semantics and
    /// constant-power panning. Allocation-free; pointer form is the real-time path.
    void sumTracksWithMuteSolo (const MixTrackState* states,
                                const float* const* monoInputs,
                                int count,
                                float* outL, float* outR, int numSamples,
                                double subBusGainDb) noexcept;

    inline void sumTracksWithMuteSolo (const std::vector<MixTrackState>& states,
                                       const std::vector<const float*>& monoInputs,
                                       float* outL, float* outR, int numSamples,
                                       double subBusGainDb)
    {
        const int count = static_cast<int> (std::min (states.size(), monoInputs.size()));
        sumTracksWithMuteSolo (states.data(), monoInputs.data(), count,
                               outL, outR, numSamples, subBusGainDb);
    }

    /// Console model for the plugin. Holds a fixed number of track states; the summing
    /// path is allocation-free.
    class MixConsole
    {
    public:
        void prepare (int maxTracks);
        void reset() noexcept;

        void setTrack (int index, const MixTrackState& state) noexcept;
        const MixTrackState* track (int index) const noexcept;

        double subBusGainDb { 0.0 };

        /// Sum `monoInputs` (indexed by track order) into outL/outR. Allocation-free.
        void sumInto (const std::vector<const float*>& monoInputs,
                      float* outL, float* outR, int numSamples) noexcept;

    private:
        std::vector<MixTrackState> tracks_;
        std::vector<const float*> inputScratch_;
        int trackCount_ { 0 };
    };
}
