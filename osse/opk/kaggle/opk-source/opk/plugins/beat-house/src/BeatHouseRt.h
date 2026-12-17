#pragma once

// Beat House - real-time glue between the BeatHouse drum engine (message
// thread) and the audio thread.
//
//  * BhPattern       - fixed-capacity snapshot of a StepSequencer pattern plus
//                      the pad-bank configuration derived from DrumClip /
//                      ChopSlicer / MpcPadBank.
//  * BhPatternQueue  - single-producer/single-consumer handoff of snapshots.
//  * BhScheduler     - line-for-line port of BeatHouse's DrumScheduler
//                      (apps/desktop/Source/Core/DrumScheduler.cpp) reading
//                      from a published snapshot instead of a StepSequencer.
//  * BhPadBank       - fixed-capacity port of MpcPadBank + MuteGroup (the
//                      originals return std::vector, which the audio thread
//                      must not allocate).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace opk::plugins::bh {

inline constexpr int kPads = 24;
inline constexpr int kMaxPatternHits = 2048;
inline constexpr int kMaxPendingReleases = 128;
inline constexpr int kMaxEventsPerBlock = 512;
inline constexpr int kStepsPerBar = 16;
inline constexpr int kLowestPercussionNote = 36;

struct BhHit {
    std::uint16_t step = 0;
    std::uint8_t pad = 0;
    std::uint8_t velocity = 100;
    std::uint8_t variation = 0;
    float timeOffsetMs = 0.0f;
};

struct BhPadConfig {
    std::int16_t sliceStart = 0;
    std::int16_t sliceCount = 1;
    std::int16_t group = -1;
};

struct BhPattern {
    int hitCount = 0;
    std::array<BhHit, kMaxPatternHits> hits{};
    std::array<BhPadConfig, kPads> pads{};
};

struct BhEvent {
    int offsetSamples = 0;
    int padIndex = 0;
    int velocity = 100;
    int variation = 0;
    bool noteOff = false;
};

// SPSC ring. The message thread pushes complete snapshots; the audio thread
// consumes the newest one and releases every slot it has seen. A slot is only
// written by the producer while the consumer owns a different one, so there
// is no data race on the snapshot payload.
class BhPatternQueue {
  public:
    static constexpr int kCapacity = 8;

    // Message thread. Returns false when the audio thread has not caught up
    // (the caller retries; with 8 slots and one consume per block this never
    // spins in practice).
    bool push(const BhPattern& pattern) noexcept {
        const std::uint32_t written = written_.load(std::memory_order_relaxed);
        const std::uint32_t read = read_.load(std::memory_order_acquire);
        if (written - read >= static_cast<std::uint32_t>(kCapacity)) return false;
        slots_[written % static_cast<std::uint32_t>(kCapacity)] = pattern;
        written_.store(written + 1, std::memory_order_release);
        return true;
    }

    // Audio thread. Copies the newest published snapshot, if any.
    bool consumeNewest(BhPattern& out) noexcept {
        const std::uint32_t written = written_.load(std::memory_order_acquire);
        const std::uint32_t read = read_.load(std::memory_order_relaxed);
        if (written == read) return false;
        out = slots_[(written - 1) % static_cast<std::uint32_t>(kCapacity)];
        read_.store(written, std::memory_order_release);
        return true;
    }

  private:
    std::array<BhPattern, kCapacity> slots_{};
    std::atomic<std::uint32_t> written_{0};
    std::atomic<std::uint32_t> read_{0};
};

inline std::int64_t floorDiv(std::int64_t value, std::int64_t divisor) noexcept {
    const std::int64_t quotient = value / divisor;
    const bool negativeRemainder = (value % divisor) != 0 && ((value < 0) != (divisor < 0));
    return negativeRemainder ? quotient - 1 : quotient;
}

// Port of beathouse::DrumScheduler. Same timing math, same pending-release
// bookkeeping and the same dropped-event accounting; the hit table arrives as
// a BhPattern snapshot instead of a StepSequencer.
class BhScheduler {
  public:
    void prepare(double sampleRate) noexcept {
        sampleRate_.store(sampleRate > 0.0 ? sampleRate : 48000.0);
        reset();
    }

    // Clears playback position state; keeps the loaded pattern.
    void reset() noexcept {
        numPendingReleases_ = 0;
        expectedNextSample_ = 0;
        hasPosition_ = false;
        droppedEvents_ = 0;
    }

    void clearPattern() noexcept {
        hitCount_ = 0;
        reset();
    }

    void loadPattern(const BhPattern& pattern) noexcept {
        hitCount_ = pattern.hitCount < kMaxPatternHits ? pattern.hitCount : kMaxPatternHits;
        for (int i = 0; i < hitCount_; ++i) {
            const BhHit& in = pattern.hits[static_cast<std::size_t>(i)];
            HitEntry& entry = hits_[static_cast<std::size_t>(i)];
            entry.padIndex = in.pad < kPads ? in.pad : kPads - 1;
            entry.step = in.step;
            entry.velocity = in.velocity < 1 ? 1 : (in.velocity > 127 ? 127 : in.velocity);
            entry.variation = in.variation;
            entry.timeOffsetMs = static_cast<double>(in.timeOffsetMs);
        }
        numPendingReleases_ = 0;
        hasPosition_ = false;
    }

    void setBars(int bars) noexcept {
        bars_.store(bars < 1 ? 1 : (bars > 64 ? 64 : bars));
    }
    int bars() const noexcept { return bars_.load(); }

    void setEnabled(bool enabled) noexcept { enabled_.store(enabled); }
    bool isEnabled() const noexcept { return enabled_.load(); }

    int numHits() const noexcept { return hitCount_; }
    int droppedEvents() const noexcept { return droppedEvents_; }
    std::int64_t totalTriggers() const noexcept { return totalTriggers_.load(); }
    int lastStep() const noexcept { return lastStep_; }

    int renderBlock(std::int64_t blockStartSample, double bpm, bool playing, int numSamples,
                    BhEvent* outEvents, int maxOutEvents) noexcept {
        if (outEvents == nullptr || maxOutEvents <= 0 || numSamples <= 0) return 0;

        int count = 0;
        const std::int64_t blockEnd = blockStartSample + numSamples;

        lastStep_ = -1;
        if (playing && numSamples > 0) {
            const double tempo = bpm > 0.0 ? bpm : 120.0;
            const double samplesPerStep = (60.0 / tempo / 4.0) * sampleRate_.load();
            if (samplesPerStep > 0.0) {
                const std::int64_t step = floorDiv(blockStartSample,
                                                  std::max<std::int64_t>(1, static_cast<std::int64_t>(samplesPerStep)));
                lastStep_ = static_cast<int>(((step % kStepsPerBar) + kStepsPerBar) % kStepsPerBar);
            }
        }

        const double rate = sampleRate_.load();

        // A jump in the transport position (seek/loop) invalidates queued releases.
        if (hasPosition_ && blockStartSample != expectedNextSample_) {
            for (int index = 0; index < numPendingReleases_; ++index) {
                if (count < maxOutEvents) {
                    outEvents[count++] = {0, pendingReleases_[static_cast<std::size_t>(index)].padIndex, 0, 0, true};
                } else {
                    ++droppedEvents_;
                }
            }
            numPendingReleases_ = 0;
        }

        flushPendingReleases(blockStartSample, numSamples, outEvents, count, maxOutEvents);

        expectedNextSample_ = blockEnd;
        hasPosition_ = true;

        if (!playing || !enabled_.load() || hitCount_ == 0) return count;

        const double tempo = bpm > 0.0 ? bpm : 120.0;
        const double samplesPerStep = (60.0 / tempo / 4.0) * rate;
        const std::int64_t stepsInLoop = static_cast<std::int64_t>(std::max(1, bars_.load())) * kStepsPerBar;
        const std::int64_t loopLength = std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(static_cast<double>(stepsInLoop) * samplesPerStep)));
        const std::int64_t gateSamples = std::max<std::int64_t>(1, static_cast<std::int64_t>(std::llround(samplesPerStep * 0.25)));

        for (int index = 0; index < hitCount_; ++index) {
            const HitEntry& hit = hits_[static_cast<std::size_t>(index)];
            const std::int64_t hitOffset = static_cast<std::int64_t>(std::llround(
                static_cast<double>(hit.step) * samplesPerStep + hit.timeOffsetMs * 0.001 * rate));

            std::int64_t iteration = floorDiv(blockStartSample - hitOffset, loopLength);

            for (int candidate = 0; candidate < 2; ++candidate, ++iteration) {
                const std::int64_t absolute = iteration * loopLength + hitOffset;
                if (absolute < blockStartSample || absolute >= blockEnd) continue;
                if (count >= maxOutEvents) {
                    ++droppedEvents_;
                    continue;
                }
                outEvents[count++] = {static_cast<int>(absolute - blockStartSample), hit.padIndex, hit.velocity, hit.variation, false};
                queueRelease(absolute + gateSamples, hit.padIndex);
                totalTriggers_.fetch_add(1, std::memory_order_relaxed);
            }
        }
        return count;
    }

  private:
    struct HitEntry {
        int padIndex = 0;
        int step = 0;
        int velocity = 100;
        int variation = 0;
        double timeOffsetMs = 0.0;
    };

    struct PendingRelease {
        std::int64_t sample = 0;
        int padIndex = 0;
    };

    void queueRelease(std::int64_t absoluteSample, int padIndex) noexcept {
        if (numPendingReleases_ >= kMaxPendingReleases) {
            int oldest = 0;
            for (int index = 1; index < numPendingReleases_; ++index) {
                if (pendingReleases_[static_cast<std::size_t>(index)].sample <
                    pendingReleases_[static_cast<std::size_t>(oldest)].sample) {
                    oldest = index;
                }
            }
            pendingReleases_[static_cast<std::size_t>(oldest)] = {absoluteSample, padIndex};
            return;
        }
        pendingReleases_[static_cast<std::size_t>(numPendingReleases_++)] = {absoluteSample, padIndex};
    }

    void flushPendingReleases(std::int64_t blockStartSample, int numSamples, BhEvent* outEvents,
                              int& count, int maxOutEvents) noexcept {
        const std::int64_t blockEnd = blockStartSample + numSamples;
        int kept = 0;
        for (int index = 0; index < numPendingReleases_; ++index) {
            const PendingRelease pending = pendingReleases_[static_cast<std::size_t>(index)];
            if (pending.sample >= blockEnd) {
                pendingReleases_[static_cast<std::size_t>(kept++)] = pending;
                continue;
            }
            if (count < maxOutEvents) {
                const std::int64_t offset = std::clamp<std::int64_t>(
                    pending.sample - blockStartSample, 0, numSamples - 1);
                outEvents[count++] = {static_cast<int>(offset), pending.padIndex, 0, 0, true};
            } else {
                ++droppedEvents_;
            }
        }
        numPendingReleases_ = kept;
    }

    std::array<HitEntry, kMaxPatternHits> hits_{};
    int hitCount_ = 0;
    std::array<PendingRelease, kMaxPendingReleases> pendingReleases_{};
    int numPendingReleases_ = 0;
    std::atomic<int> bars_{4};
    std::atomic<bool> enabled_{true};
    std::atomic<double> sampleRate_{48000.0};
    std::atomic<std::int64_t> totalTriggers_{0};
    int droppedEvents_ = 0;
    std::int64_t expectedNextSample_ = 0;
    bool hasPosition_ = false;
    int lastStep_ = -1;
};

// Port of MpcPadBank + MuteGroup with fixed storage. `released` is a bitmask
// over pads (the original returns a std::vector in entry-insertion order; the
// set of released pads is identical).
class BhPadBank {
  public:
    struct Trigger {
        int slice = -1;
        std::uint32_t released = 0;
    };

    void reset() noexcept {
        sliceStart_.fill(0);
        sliceCount_.fill(1);
        group_.fill(-1);
        rr_.fill(0);
        active_.fill(false);
    }

    void configure(const BhPattern& pattern) noexcept {
        for (int pad = 0; pad < kPads; ++pad) {
            const BhPadConfig& config = pattern.pads[static_cast<std::size_t>(pad)];
            sliceStart_[static_cast<std::size_t>(pad)] = config.sliceStart;
            sliceCount_[static_cast<std::size_t>(pad)] = config.sliceCount;
            group_[static_cast<std::size_t>(pad)] = config.group;
            if (config.sliceCount <= 0) sliceCount_[static_cast<std::size_t>(pad)] = 1;
        }
    }

    void assignSlices(int pad, int sliceStart, int sliceCount, int group) noexcept {
        if (pad < 0 || pad >= kPads) return;
        sliceStart_[static_cast<std::size_t>(pad)] = sliceStart;
        sliceCount_[static_cast<std::size_t>(pad)] = sliceCount < 1 ? 1 : sliceCount;
        group_[static_cast<std::size_t>(pad)] = group;
    }

    void assignGroup(int pad, int group) noexcept {
        if (pad < 0 || pad >= kPads) return;
        group_[static_cast<std::size_t>(pad)] = group;
    }

    int sliceStart(int pad) const noexcept {
        return pad >= 0 && pad < kPads ? sliceStart_[static_cast<std::size_t>(pad)] : 0;
    }
    int sliceCount(int pad) const noexcept {
        return pad >= 0 && pad < kPads ? sliceCount_[static_cast<std::size_t>(pad)] : 0;
    }
    int groupOf(int pad) const noexcept {
        return pad >= 0 && pad < kPads ? group_[static_cast<std::size_t>(pad)] : -1;
    }
    bool isActive(int pad) const noexcept {
        return pad >= 0 && pad < kPads && active_[static_cast<std::size_t>(pad)];
    }

    Trigger triggerWithChoke(int pad) noexcept {
        Trigger result;
        if (pad < 0 || pad >= kPads) return result;

        // MuteGroup::trigger
        const int group = group_[static_cast<std::size_t>(pad)];
        if (group >= 0) {
            for (int other = 0; other < kPads; ++other) {
                if (other == pad) continue;
                if (active_[static_cast<std::size_t>(other)] &&
                    group_[static_cast<std::size_t>(other)] == group) {
                    active_[static_cast<std::size_t>(other)] = false;
                    result.released |= 1u << static_cast<unsigned>(other);
                }
            }
        }
        active_[static_cast<std::size_t>(pad)] = true;

        // MpcPadBank::trigger round robin over the assigned slices.
        const int count = sliceCount_[static_cast<std::size_t>(pad)];
        if (count > 0) {
            int& counter = rr_[static_cast<std::size_t>(pad)];
            result.slice = sliceStart_[static_cast<std::size_t>(pad)] + counter % count;
            counter = (counter + 1) % count;
        }
        return result;
    }

    void choke(int pad) noexcept {
        const int group = groupOf(pad);
        if (group < 0) return;
        for (int other = 0; other < kPads; ++other) {
            if (active_[static_cast<std::size_t>(other)] &&
                group_[static_cast<std::size_t>(other)] == group) {
                active_[static_cast<std::size_t>(other)] = false;
            }
        }
    }

    void releaseAll() noexcept { active_.fill(false); }

  private:
    std::array<int, kPads> sliceStart_{};
    std::array<int, kPads> sliceCount_{};
    std::array<int, kPads> group_{};
    std::array<int, kPads> rr_{};
    std::array<bool, kPads> active_{};
};

} // namespace opk::plugins::bh
