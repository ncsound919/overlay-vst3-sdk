#pragma once

#include <cstdint>

namespace selfsynth::common {

/// Deterministic SplitMix64 generator.
///
/// Every random value in the platform must derive from an explicit seed so that
/// a progression can be reproduced exactly (PLATFORM.md §6). This generator is
/// intentionally small, portable and free of standard-library distribution
/// implementation differences.
class Rng {
  public:
    using result_type = std::uint64_t;

    explicit constexpr Rng(std::uint64_t seed = 0) noexcept : state_(seed) {}

    [[nodiscard]] constexpr auto next() noexcept -> std::uint64_t {
        state_ += 0x9E3779B97F4A7C15ULL;
        auto z = state_;
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31U);
    }

    /// Uniform integer in [0, bound). `bound` must be non-zero.
    [[nodiscard]] constexpr auto uniform(std::uint32_t bound) noexcept -> std::uint32_t {
        if (bound == 0) {
            return 0;
        }
        // Lemire's multiply-shift method over a 32-bit draw: unbiased enough for
        // musical choices and free of modulo bias creeping into seeded output.
        const auto draw = static_cast<std::uint32_t>(next() >> 32U);
        const auto product = static_cast<std::uint64_t>(draw) * bound;
        return static_cast<std::uint32_t>(product >> 32U);
    }

    /// Uniform double in [0.0, 1.0).
    [[nodiscard]] constexpr auto unit() noexcept -> double {
        return static_cast<double>(next() >> 11U) * 0x1.0p-53;
    }

    [[nodiscard]] constexpr auto state() const noexcept -> std::uint64_t { return state_; }

    constexpr void reseed(std::uint64_t seed) noexcept { state_ = seed; }

  private:
    std::uint64_t state_;
};

} // namespace selfsynth::common
