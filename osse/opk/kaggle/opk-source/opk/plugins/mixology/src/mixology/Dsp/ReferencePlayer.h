#pragma once

// Re-expressed from Mixology `Source/Dsp/ReferencePlayer.h` without JUCE.
//
// The JUCE plugin owned a `juce::AudioBuffer` behind a spin lock the audio
// thread only ever *tried* to enter. OPK forbids locks on the audio thread, so
// the buffer is published through a hazard-pointer swap: the message thread
// exchanges an immutable `ReferenceData` and frees the previous one only once
// no audio block is reading it (`reading_`). The audio thread never waits, and
// a block that races a swap simply skips the reference for that block.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "WavFile.h"
#include "LufsMeter.h"

namespace mixology
{
    /// Immutable once published: the audio thread may read it, never writes it.
    struct ReferenceData
    {
        std::vector<float> left;
        std::vector<float> right;
        double fileRate { kFallbackSampleRate };
        double lufs { -70.0 };
        std::string name;
        std::uint64_t generation { 0 };

        int frames() const noexcept { return static_cast<int> (left.size()); }
        double durationSeconds() const noexcept
        {
            return fileRate > 0.0 ? static_cast<double> (frames()) / fileRate : 0.0;
        }
    };

    /// Message thread writes, audio thread reads. The previous buffer is
    /// retired and freed on a later message-thread call.
    class ReferenceStore
    {
    public:
        /// Decodes a WAV file (bounded to kMaxFrames) and publishes it.
        bool loadWav (const std::string& path, std::string& error);
        /// Publishes already-decoded stereo samples (tests / in-memory use).
        bool setBuffer (const float* left, const float* right, int frames,
                        double fileRate, const std::string& label, std::string& error);
        void clear();

        /// Frees retired buffers the audio thread can no longer reach.
        /// Message thread only; safe to call at any time.
        void collectGarbage();

        bool hasBuffer() const noexcept { return active_.load (std::memory_order_acquire) != nullptr; }
        double integratedLufs() const noexcept;
        double durationSeconds() const noexcept;
        std::string name() const;

        // --- audio thread ---------------------------------------------------
        /// Returns the published buffer, or null when none is loaded or a swap
        /// raced this block. Must be paired with release().
        const ReferenceData* acquire() noexcept
        {
            ReferenceData* data = active_.load (std::memory_order_acquire);
            if (data == nullptr)
                return nullptr;
            reading_.store (data, std::memory_order_seq_cst);
            if (active_.load (std::memory_order_seq_cst) != data)
            {
                // A load swapped the buffer between the two loads: back off
                // before touching the samples.
                reading_.store (nullptr, std::memory_order_seq_cst);
                return nullptr;
            }
            return data;
        }

        void release() noexcept { reading_.store (nullptr, std::memory_order_release); }

        static constexpr int kMaxFrames = 1 << 24; // ~5.8 min at 48 kHz, 128 MiB stereo

    private:
        void retire (ReferenceData* data);

        std::atomic<ReferenceData*> active_ { nullptr };
        std::atomic<ReferenceData*> reading_ { nullptr };
        std::vector<std::unique_ptr<ReferenceData>> retired_; // message thread only
        std::uint64_t nextGeneration_ { 1 };                   // message thread only
    };

    /// Playback head and latency-alignment delay for the reference stream.
    /// Audio thread only (after prepare()).
    class ReferencePlayer
    {
    public:
        void prepare (double hostRate);
        void reset() noexcept;

        /// Renders `n` frames of the reference into l/r, delayed by
        /// `delaySamples` so it lines up with the processed chain, scaled by
        /// `gain`. `advance` is false while the mix is auditioned, so switching
        /// back to B resumes where it stopped instead of silently drifting.
        void render (const ReferenceData& reference, float* l, float* r, int n,
                     int delaySamples, float gain, bool advance) noexcept;

    private:
        static constexpr int kDelayCapacity = 8192; // > 20 ms at 96 kHz

        double hostRate_ { kFallbackSampleRate };
        double position_ { 0.0 };
        std::uint64_t lastGeneration_ { 0 };

        std::vector<float> delayL_, delayR_;
        int delayWrite_ { 0 };
    };
}
