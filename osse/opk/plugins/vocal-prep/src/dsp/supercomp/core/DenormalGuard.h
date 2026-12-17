#pragma once

#if defined(__SSE__) || defined(_M_X64) || defined(_M_IX86)
  #include <xmmintrin.h>
  #define SUPERCOMP_HAS_SSE 1
#else
  #define SUPERCOMP_HAS_SSE 0
#endif

namespace supercomp::dsp {

// RAII FTZ/DAZ guard for audio thread. No allocation, no locks.
class DenormalGuard {
public:
    DenormalGuard() noexcept {
#if SUPERCOMP_HAS_SSE
        oldState_ = _mm_getcsr();
        _mm_setcsr(oldState_ | 0x8040); // FTZ | DAZ
#endif
    }
    ~DenormalGuard() noexcept {
#if SUPERCOMP_HAS_SSE
        _mm_setcsr(oldState_);
#endif
    }
    DenormalGuard(const DenormalGuard&) = delete;
    DenormalGuard& operator=(const DenormalGuard&) = delete;
private:
#if SUPERCOMP_HAS_SSE
    unsigned int oldState_ = 0;
#endif
};

[[nodiscard]] inline float flushDenormal(float v) noexcept {
    // Branchless-ish tiny flush for non-SSE paths / extra safety.
    constexpr float kTiny = 1.0e-15f;
    return (v > -kTiny && v < kTiny) ? 0.0f : v;
}

} // namespace supercomp::dsp
