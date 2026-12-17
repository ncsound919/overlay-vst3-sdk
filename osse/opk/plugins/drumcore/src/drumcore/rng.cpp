#include "drum/rng.h"

namespace drum {

uint64_t Rng::mix(uint64_t x) {
  x += 0x9e3779b97f4a7c15ULL;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
  return x ^ (x >> 31);
}

void Rng::reseed(uint64_t seed, uint64_t stream) {
  const uint64_t s = mix(seed);
  state_ = 0;
  inc_ = (mix(stream ^ 0xa0761d6478bd642fULL) << 1u) | 1u;
  u32();
  state_ += s;
  u32();
}

uint32_t Rng::u32() {
  const uint64_t old = state_;
  state_ = old * 6364136223846793005ULL + inc_;
  const uint32_t xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
  const uint32_t rot = static_cast<uint32_t>(old >> 59u);
  return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
}

double Rng::u01() {
  const uint64_t a = u32();
  const uint64_t b = u32();
  return static_cast<double>((a << 21) ^ b) * (1.0 / 9007199254740992.0);
}

Rng Rng::derive(uint64_t salt) const {
  return Rng(mix(state_ ^ mix(salt)), mix(inc_ ^ (salt + 0x2545f4914f6cdd1dULL)));
}

}  // namespace drum
