#pragma once

// Deterministic xorshift32 RNG (OPK determinism rule: no time-seeded random).
// Replaces juce::Random in the ported engine; every voice and the grain cloud
// seed from a stable voice/engine seed, so identical input renders identical
// output.

#include <cstdint>

namespace romp {

class Rng {
  public:
    explicit Rng(std::uint32_t seed = 0x9e3779b9u) : state_(seed != 0 ? seed : 0x9e3779b9u) {}

    void seed(std::uint32_t seed) noexcept { state_ = seed != 0 ? seed : 0x9e3779b9u; }

    std::uint32_t next() noexcept {
        std::uint32_t s = state_;
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        state_ = s;
        return s;
    }

    int nextInt(int bound) noexcept {
        return bound <= 0 ? 0 : static_cast<int>(next() % static_cast<std::uint32_t>(bound));
    }

    // 0..1 with 24 bits of resolution (mirrors juce::Random::nextFloat).
    float nextFloat() noexcept {
        return static_cast<float>(next() >> 8) / 16777216.0f;
    }

    double nextDouble() noexcept {
        return static_cast<double>(next() & 0xffffffu) / 16777216.0;
    }

  private:
    std::uint32_t state_;
};

} // namespace romp
