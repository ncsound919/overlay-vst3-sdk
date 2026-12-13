#pragma once

#include "StepSequencer.h"

#include <atomic>
#include <cstdint>

namespace beathouse
{

/** Transport-synced drum scheduler (16th grid -> sample-accurate MIDI).

    The grid is copied into a fixed-capacity table when it is set, so the audio
    thread only walks preallocated arrays: no allocation, locks, file, network
    or UI access inside renderBlock(). Setting a pattern must happen with the
    audio callback suspended (Engine::setDrumPattern does that).

    Timing is derived from the transport sample position at the current tempo,
    so a seek or tempo change resyncs without any explicit call. The pattern
    loops over `bars` bars; a transport discontinuity flushes pending note-offs
    so no voice is left hanging after a jump.
*/
class DrumScheduler final
{
public:
    static constexpr int maxHits = 2048;
    static constexpr int maxEventsPerBlock = 512;
    static constexpr int maxPendingReleases = 128;

    /** Percussion pad 0 is MIDI note 36 (docs/drums/PERCUSSION-MAPPING.md). */
    static constexpr int lowestPercussionNote = 36;
    static constexpr int percussionPadCount = 24;

    struct Event
    {
        int offsetSamples = 0;
        int padIndex = 0;
        int velocity = 100;
        bool noteOff = false;
    };

    void prepare (double sampleRate) noexcept;

    /** Copies the grid (main hits + ghost layer). Audio callback suspended. */
    void setPattern (const StepSequencer& grid) noexcept;
    void clear() noexcept;

    bool hasPattern() const noexcept { return numHits > 0; }
    int getNumHits() const noexcept { return numHits; }
    int getDroppedHits() const noexcept { return droppedHits; }

    void setBars (int bars) noexcept;
    int getBars() const noexcept { return bars.load(); }

    void setEnabled (bool shouldPlay) noexcept { enabled.store (shouldPlay); }
    bool isEnabled() const noexcept { return enabled.load(); }

    int64_t getTotalTriggers() const noexcept { return totalTriggers.load(); }
    int getDroppedEvents() const noexcept { return droppedEvents; }

    /** Emits the hits starting inside this block; returns the event count. */
    int renderBlock (int64_t blockStartSample, double bpm, bool playing,
                     int numSamples, Event* outEvents, int maxOutEvents) noexcept;

private:
    struct HitEntry
    {
        int padIndex = 0;
        int step = 0;
        int velocity = 100;
        double timeOffsetMs = 0.0;
    };

    struct PendingRelease
    {
        int64_t sample = 0;
        int padIndex = 0;
    };

    void flushPendingReleases (int64_t blockStartSample, int numSamples,
                               Event* outEvents, int& count, int maxOutEvents) noexcept;
    void queueRelease (int64_t absoluteSample, int padIndex) noexcept;

    HitEntry hits[maxHits];
    int numHits = 0;
    int droppedHits = 0;

    PendingRelease pendingReleases[maxPendingReleases];
    int numPendingReleases = 0;

    std::atomic<int> bars { 1 };
    std::atomic<bool> enabled { true };
    std::atomic<double> sampleRate { 48000.0 };
    std::atomic<int64_t> totalTriggers { 0 };
    int droppedEvents = 0;

    int64_t expectedNextSample = 0;
    bool hasPosition = false;
};

} // namespace beathouse
