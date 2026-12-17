#pragma once

// 16-step x 16-pad pattern with 4-bit velocity per cell. Each step is one
// 64-bit atomic (pad p lives in nibble p), so the audio thread reads a whole
// step without locks while the UI edits it on the message thread.

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace drumo {

inline constexpr int kNumPads = 16;
inline constexpr int kNumSteps = 16;
inline constexpr int kMaxVelocity = 15;

class PatternStore {
  public:
    void clear() noexcept {
        for (auto& cell : steps_) cell.store(0, std::memory_order_relaxed);
        accents_.store(0, std::memory_order_relaxed);
    }

    // ------------------------------------------------------ message thread --
    // Click: off <-> normal. Shift-click: ghost -> normal -> accent -> off.
    void toggle(int pad, int step) noexcept {
        if (!valid(pad, step)) return;
        setVelocity(pad, step, velocity(pad, step) > 0 ? 0 : 12);
    }

    void cycleVelocity(int pad, int step) noexcept {
        if (!valid(pad, step)) return;
        const int current = velocity(pad, step);
        const int next = current == 0 ? 6 : current == 6 ? 10 : current == 10 ? 14 : 0;
        setVelocity(pad, step, next);
    }

    void setVelocity(int pad, int step, int value) noexcept {
        if (!valid(pad, step)) return;
        const std::uint64_t shift = static_cast<std::uint64_t>(pad * 4);
        const std::uint64_t mask = 0xFull << shift;
        const std::uint64_t nibble =
            static_cast<std::uint64_t>(std::clamp(value, 0, kMaxVelocity)) << shift;
        auto& cell = steps_[step];
        cell.store((cell.load(std::memory_order_relaxed) & ~mask) | nibble,
                   std::memory_order_relaxed);
    }

    // Legacy 16-bit mask helper: a set bit becomes a normal hit.
    void setStep(int step, std::uint16_t mask) noexcept {
        if (step < 0 || step >= kNumSteps) return;
        std::uint64_t packed = 0;
        for (int pad = 0; pad < kNumPads; ++pad) {
            if ((mask & (1u << pad)) != 0) {
                packed |= static_cast<std::uint64_t>(12) << (pad * 4);
            }
        }
        steps_[step].store(packed, std::memory_order_relaxed);
    }

    void setStepBits(int step, std::uint64_t bits) noexcept {
        if (step < 0 || step >= kNumSteps) return;
        steps_[step].store(bits, std::memory_order_relaxed);
    }

    void toggleAccent(int step) noexcept {
        if (step < 0 || step >= kNumSteps) return;
        accents_.fetch_xor(1u << step, std::memory_order_relaxed);
    }

    void setAccents(std::uint32_t bits) noexcept {
        accents_.store(bits & 0xFFFFu, std::memory_order_relaxed);
    }

    // ---------------------------------------------------- pattern surgery --
    void shiftLeft() noexcept {
        const std::uint64_t first = steps_[0].load(std::memory_order_relaxed);
        for (int step = 0; step < kNumSteps - 1; ++step) {
            steps_[step].store(steps_[step + 1].load(std::memory_order_relaxed),
                               std::memory_order_relaxed);
        }
        steps_[kNumSteps - 1].store(first, std::memory_order_relaxed);
        rotateAccents(false);
    }

    void shiftRight() noexcept {
        const std::uint64_t last = steps_[kNumSteps - 1].load(std::memory_order_relaxed);
        for (int step = kNumSteps - 1; step > 0; --step) {
            steps_[step].store(steps_[step - 1].load(std::memory_order_relaxed),
                               std::memory_order_relaxed);
        }
        steps_[0].store(last, std::memory_order_relaxed);
        rotateAccents(true);
    }

    void reverse() noexcept {
        std::uint64_t data[kNumSteps];
        for (int step = 0; step < kNumSteps; ++step) {
            data[step] = steps_[step].load(std::memory_order_relaxed);
        }
        for (int step = 0; step < kNumSteps; ++step) {
            steps_[step].store(data[kNumSteps - 1 - step], std::memory_order_relaxed);
        }
        std::uint32_t bits = accents_.load(std::memory_order_relaxed);
        std::uint32_t flipped = 0;
        for (int step = 0; step < kNumSteps; ++step) {
            if ((bits & (1u << step)) != 0) flipped |= 1u << (kNumSteps - 1 - step);
        }
        accents_.store(flipped, std::memory_order_relaxed);
    }

    // Euclidean rhythm on one track: pulses evenly spread over 16 steps.
    void euclid(int pad, int pulses) noexcept {
        if (pad < 0 || pad >= kNumPads) return;
        const int hits = std::clamp(pulses, 1, kNumSteps);
        for (int step = 0; step < kNumSteps; ++step) {
            const bool on = ((step * hits) % kNumSteps) < hits;
            setVelocity(pad, step, on ? 12 : 0);
        }
    }

    // -------------------------------------------------------- any thread --
    int velocity(int pad, int step) const noexcept {
        if (!valid(pad, step)) return 0;
        return static_cast<int>(
            (steps_[step].load(std::memory_order_relaxed) >> (pad * 4)) & 0xFull);
    }

    std::uint64_t stepBits(int step) const noexcept {
        if (step < 0 || step >= kNumSteps) return 0;
        return steps_[step].load(std::memory_order_relaxed);
    }

    std::uint16_t stepMask(int step) const noexcept {
        const std::uint64_t bits = stepBits(step);
        std::uint16_t mask = 0;
        for (int pad = 0; pad < kNumPads; ++pad) {
            if (((bits >> (pad * 4)) & 0xFull) != 0) mask |= static_cast<std::uint16_t>(1u << pad);
        }
        return mask;
    }

    bool padOn(int pad, int step) const noexcept { return velocity(pad, step) > 0; }

    bool accent(int step) const noexcept {
        if (step < 0 || step >= kNumSteps) return false;
        return (accents_.load(std::memory_order_relaxed) & (1u << step)) != 0;
    }

    std::uint32_t accents() const noexcept {
        return accents_.load(std::memory_order_relaxed);
    }

    bool any() const noexcept {
        for (int step = 0; step < kNumSteps; ++step) {
            if (stepBits(step) != 0) return true;
        }
        return false;
    }

  private:
    static bool valid(int pad, int step) noexcept {
        return pad >= 0 && pad < kNumPads && step >= 0 && step < kNumSteps;
    }

    void rotateAccents(bool right) noexcept {
        const std::uint32_t bits = accents_.load(std::memory_order_relaxed);
        const std::uint32_t rotated =
            ((bits << 1) | (bits >> (kNumSteps - 1))) & 0xFFFFu;
        accents_.store(right ? rotated : ((bits >> 1) | ((bits & 1u) << (kNumSteps - 1))),
                       std::memory_order_relaxed);
    }

    std::atomic<std::uint64_t> steps_[kNumSteps]{};
    std::atomic<std::uint32_t> accents_{0};
};

} // namespace drumo
