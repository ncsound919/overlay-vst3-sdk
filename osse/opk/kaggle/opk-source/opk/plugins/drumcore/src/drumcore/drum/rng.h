// drum/rng.h - PCG32, seeded and stream-split.
//
// All randomness in the engine comes from this. It is integer-only, so it is
// bit-identical on every platform. derive() gives each voice (and each hit)
// its own stream: editing the snare's seed never shifts the kick's noise.
#pragma once

#include <cstdint>

namespace drum {

class Rng {
 public:
  Rng() = default;
  explicit Rng(uint64_t seed, uint64_t stream = 0) { reseed(seed, stream); }

  void reseed(uint64_t seed, uint64_t stream = 0);

  uint32_t u32();
  // Uniform [0,1). 53 significant bits.
  double u01();
  // Uniform [-1,1).
  double sym() { return u01() * 2.0 - 1.0; }
  double range(double lo, double hi) { return lo + (hi - lo) * u01(); }
  bool chance(double p) { return u01() < p; }

  // A statistically independent stream, derived from this one's seed material.
  Rng derive(uint64_t salt) const;

  static uint64_t mix(uint64_t x);

 private:
  uint64_t state_ = 0x853c49e6748fea9bULL;
  uint64_t inc_ = 0xda3e39cb94b95bdbULL;
};

}  // namespace drum
