#pragma once

// =============================================================================
// ChordSync — one musical clock for the whole ChordStudio plugin suite.
//
// Every instance of every suite plugin can join a "sync group". Within a group
// one instance is elected leader and publishes tempo, musical position and
// transport state into a named, lock-free shared-memory block; the others read
// it. That gives the family a single clock even when the host does not provide
// a playhead, when several instances sit on different tracks, or when the user
// runs more than one host at a time.
//
// Design constraints (this is read on an audio thread):
//   * no allocation, no locks, no syscalls after prepare();
//   * torn reads are impossible: the payload is guarded by a seqlock;
//   * a stalled or crashed leader is replaced by the next instance, because
//     leadership is a pure function of (lowest live instance id);
//   * a missing / unsupported OS feature degrades to the host clock, it never
//     throws or blocks.
//
// Header only in its public surface; the OS layer lives in ChordSync.cpp.
// =============================================================================

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>

namespace chordsync
{
    // Bumped whenever the shared block layout changes. A block with another
    // version is ignored (not reinterpreted) so an old plugin that is still
    // loaded cannot corrupt a newer one.
    inline constexpr std::uint32_t blockVersion = 1;
    inline constexpr std::uint32_t blockMagic = 0x4353594Eu; // 'CSYN'

    inline constexpr int maxGroups = 8;
    inline constexpr int maxParticipants = 16;

    // How long an instance may go without a heartbeat before it is considered
    // gone and leadership moves on.
    inline constexpr std::uint64_t defaultStaleMs = 1500;

    // -------------------------------------------------------------------------
    // Transport: everything a plugin needs in order to line up with its peers.
    // -------------------------------------------------------------------------
    struct Transport
    {
        double bpm { 120.0 };
        double ppq { 0.0 };          // quarter notes since the transport started
        bool   playing { false };
        bool   valid { false };      // false => caller should fall back
        int    timeSigNum { 4 };
        int    timeSigDen { 4 };
        double sampleRate { 48000.0 };

        double beatsToSeconds (double beats) const noexcept
        {
            return beats * 60.0 / (bpm > 1.0 ? bpm : 120.0);
        }

        // Position in the bar as 0..1, for bar-locked modulation.
        double barPhase() const noexcept
        {
            const double quartersPerBar = 4.0 * (double) timeSigNum / (double) (timeSigDen > 0 ? timeSigDen : 4);
            return fraction (ppq / (quartersPerBar > 0.0 ? quartersPerBar : 4.0));
        }

        // 0..1 phase for a cycle that lasts `beats` quarter notes.
        double phaseFor (double beats) const noexcept
        {
            return beats > 1.0e-9 ? fraction (ppq / beats) : 0.0;
        }

        static double fraction (double v) noexcept
        {
            double f = v - std::floor (v);
            return f < 0.0 ? f + 1.0 : f;
        }
    };

    enum class Source
    {
        host = 0,      // read the VST3 playhead (default; behaves like any plugin)
        shared = 1,    // follow the group leader over the shared bus
        internal = 2   // standalone tempo, no external dependency
    };

    // -------------------------------------------------------------------------
    // The shared block. Plain-old-data with atomics so it is safe to place in
    // shared memory and touch from several processes.
    // -------------------------------------------------------------------------
    namespace detail
    {
        struct alignas (64) Participant
        {
            std::atomic<std::uint32_t> id { 0 };          // 0 = free slot
            std::atomic<std::uint64_t> heartbeat { 0 };   // ms, same clock on all processes
            std::atomic<std::uint32_t> stale { 0 };       // 1 once reaped
        };

        struct alignas (64) Block
        {
            std::atomic<std::uint32_t> magic { 0 };
            std::atomic<std::uint32_t> version { 0 };
            std::atomic<std::uint32_t> ready { 0 };

            // Seqlock: odd while a writer is mid-update.
            std::atomic<std::uint32_t> seq { 0 };

            // Published transport (only the leader writes).
            std::atomic<double>   bpm { 120.0 };
            std::atomic<double>   ppq { 0.0 };
            std::atomic<std::uint32_t> playing { 0 };
            std::atomic<std::uint32_t> timeSigNum { 4 };
            std::atomic<std::uint32_t> timeSigDen { 4 };
            std::atomic<std::uint32_t> leader { 0 };
            std::atomic<std::uint64_t> publishedAt { 0 };

            Participant participants[maxParticipants];
        };

        static_assert (std::atomic<double>::is_always_lock_free,
                       "ChordSync needs lock-free 64-bit atomics");
        static_assert (std::atomic<std::uint64_t>::is_always_lock_free,
                       "ChordSync needs lock-free 64-bit atomics");
    }

    // Monotonic milliseconds shared by every process on the machine.
    std::uint64_t monotonicMs() noexcept;

    // -------------------------------------------------------------------------
    // Bus: attach / publish / read one group's block.
    // -------------------------------------------------------------------------
    class Bus
    {
    public:
        Bus() = default;
        ~Bus();

        Bus (const Bus&) = delete;
        Bus& operator= (const Bus&) = delete;

        // Joins `group` (0..maxGroups-1). Safe to call from prepareToPlay() and
        // from a constructor; re-joining a different group detaches first.
        // Returns false when shared memory is unavailable, in which case the
        // clock falls back to the host and nothing else changes.
        bool attach (int group) noexcept;
        void detach() noexcept;

        bool isAttached() const noexcept { return block != nullptr; }

        // Moves this instance's heartbeat forward. Cheap: one store.
        void heartbeat() noexcept;

        // The lowest live participant id; 0 when the bus is empty/stale.
        std::uint32_t leaderId() const noexcept;

        // True when this instance currently owns the clock.
        bool isLeader() const noexcept { return myId != 0 && leaderId() == myId; }

        // Publishes a transport snapshot. Ignored unless this instance leads.
        void publish (const Transport& t) noexcept;

        // Reads the leader's snapshot. `out.valid` is false when the block is
        // empty, uninitialised or the writer was preempted (torn read).
        void read (Transport& out) const noexcept;

        // For tests, diagnostics and UI status panels.
        struct Diagnostics
        {
            bool attached { false };
            std::uint32_t magic { 0 }, version { 0 }, ready { 0 }, seq { 0 };
            std::uint32_t leader { 0 }, myId { 0 };
            std::uint64_t publishedAt { 0 };
            double bpm { 0.0 }, ppq { 0.0 };
            int participants { 0 };
        };

        Diagnostics diagnose() const noexcept;

        std::uint32_t instanceId() const noexcept { return myId; }
        int participantCount() const noexcept;

        // Reaps instances whose heartbeat is older than `staleMs`. Called
        // automatically by heartbeat() at a low rate.
        void reap (std::uint64_t nowMs, std::uint64_t staleMs) noexcept;

        static std::string mappingName (int group);

    private:
        detail::Block* block { nullptr };
        void* osHandle { nullptr };
        bool creator { false };
        std::uint32_t myId { 0 };
        int attachedGroup { -1 };
        std::uint64_t lastHeartbeat { 0 };
        std::uint64_t lastReap { 0 };

        void release() noexcept;
    };

    // -------------------------------------------------------------------------
    // Clock: per-instance policy on top of the bus.
    //
    // The plugin feeds it whatever the host reported this block; the clock
    // decides what the plugin should actually use.
    // -------------------------------------------------------------------------
    class Clock
    {
    public:
        Clock() = default;

        void prepare (double sampleRate, int group) noexcept
        {
            sr = sampleRate > 0.0 ? sampleRate : 48000.0;
            group = group < 0 ? -1 : group;

            if (group != preparedGroup)
            {
                preparedGroup = group;
                lastPosted = {};
                current = {};
                totalSamples = 0;
                samplesAtRead = 0;
                blockBeats = 0.0;
                internalPpq = 0.0;
                internalActive = false;

                if (group >= 0 && group < maxGroups)
                    bus.attach (group);
                else
                    bus.detach();
            }
        }

        // Call once per block, before anything reads bpm()/ppq().
        void update (const Transport& hostReported, Source source, double internalBpm) noexcept
        {
            ++blockCounter;

            // Start a fresh block: ppq() is current.ppq plus the part of this
            // block already advanced.
            blockBeats = 0.0;

            const bool wantShared = source == Source::shared && bus.isAttached();

            if (wantShared)
            {
                // Only leaders publish; a follower must never clobber the
                // authoritative clock.
                bus.heartbeat();
                internalActive = false;

                if (bus.isLeader())
                {
                    Transport t = hostReported.valid ? hostReported : internalTransport (internalBpm);
                    t.valid = true;
                    bus.publish (t);
                    current = t;
                    internalActive = ! hostReported.valid;
                }
                else
                {
                    // Always read on the first block after attaching, then
                    // every 4th block: cheap, and a new instance locks onto
                    // the leader immediately rather than a block later.
                    if (! lastPosted.valid || (blockCounter & 3u) == 0u)
                    {
                        Transport posted;
                        bus.read (posted);

                        if (posted.valid)
                        {
                            lastPosted = posted;
                            samplesAtRead = totalSamples;
                        }
                    }

                    if (lastPosted.valid)
                    {
                        // Extrapolate from the moment the snapshot was taken so
                        // a follower does not quantise to the publisher's block
                        // rate. The extrapolation is recomputed, never added on
                        // top of a previous one.
                        const double beats = (double) (totalSamples - samplesAtRead)
                                             * lastPosted.bpm / 60.0 / sr;
                        current = lastPosted;
                        current.ppq = lastPosted.ppq + beats;
                    }
                    else
                    {
                        // Leader has not published yet: use the host if it has
                        // one, else hold the last known tempo.
                        current = hostReported.valid ? hostReported : internalTransport (internalBpm);
                        current.valid = true;
                        internalActive = ! hostReported.valid;
                    }
                }
            }
            else
            {
                if (bus.isAttached())
                    bus.heartbeat();

                lastPosted = {};
                current = source == Source::internal
                            ? internalTransport (internalBpm)
                            : hostReported;

                if (! current.valid)
                    current = internalTransport (internalBpm);

                current.valid = true;
                internalActive = (source == Source::internal) || ! hostReported.valid;
            }
        }

        // Advances the block cursor; call after update() with the block size.
        void advance (int numSamples) noexcept
        {
            const int n = numSamples > 0 ? numSamples : 0;

            if (n == 0)
                return;

            const double beats = (double) n * (current.bpm > 1.0 ? current.bpm : 120.0) / 60.0 / sr;

            totalSamples += n;
            blockBeats += beats;

            if (internalActive)
                internalPpq += beats;
        }

        // Position at the start of the current block, plus everything advanced
        // within it. Never double-counted.
        double ppq() const noexcept { return current.ppq + blockBeats; }
        double bpm() const noexcept { return current.bpm; }
        bool playing() const noexcept { return current.playing; }

        Transport transport() const noexcept
        {
            Transport t = current;
            t.ppq = ppq();
            return t;
        }

        double phaseFor (double beats) const noexcept
        {
            Transport t = transport();
            return t.phaseFor (beats);
        }

        double barPhase() const noexcept
        {
            Transport t = transport();
            return t.barPhase();
        }

        bool linked() const noexcept { return bus.isAttached(); }
        bool isLeader() const noexcept { return bus.isLeader(); }
        int participantCount() const noexcept { return bus.participantCount(); }
        int group() const noexcept { return preparedGroup; }

        Bus& sharedBus() noexcept { return bus; }

    private:
        Transport internalTransport (double bpmIn) const noexcept
        {
            Transport t;
            t.bpm = bpmIn > 1.0 ? bpmIn : 120.0;
            t.ppq = internalPpq;
            t.playing = true;
            t.valid = true;
            t.sampleRate = sr;
            return t;
        }

        Bus bus;
        Transport current;
        Transport lastPosted;
        double sr { 48000.0 };
        double internalPpq { 0.0 };
        double blockBeats { 0.0 };
        std::int64_t totalSamples { 0 };
        std::int64_t samplesAtRead { 0 };
        int preparedGroup { -1 };
        bool internalActive { false };
        std::uint32_t blockCounter { 0 };
    };

    // Read the host playhead into a Transport. Kept here so every plugin reads
    // it the same way (and so the failure modes are identical).
    // The template parameter is juce::AudioProcessor, which keeps this header
    // free of a JUCE dependency.
    template <typename ProcessorType>
    inline Transport readHostTransport (ProcessorType& processor, double sampleRate) noexcept
    {
        Transport t;
        t.sampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;

        if (auto* ph = processor.getPlayHead())
        {
            if (auto pos = ph->getPosition())
            {
                if (auto bpm = pos->getBpm())
                {
                    if (*bpm > 1.0)
                    {
                        t.bpm = *bpm;
                        t.valid = true;
                    }
                }

                if (auto ppq = pos->getPpqPosition())
                    t.ppq = *ppq;

                t.playing = pos->getIsPlaying();

                if (auto ts = pos->getTimeSignature())
                {
                    if (ts->numerator > 0) t.timeSigNum = ts->numerator;
                    if (ts->denominator > 0) t.timeSigDen = ts->denominator;
                }
            }
        }

        return t;
    }
}
