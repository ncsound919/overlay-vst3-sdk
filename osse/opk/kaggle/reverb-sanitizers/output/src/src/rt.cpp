#include "opk/rt/ScopedNoDenormals.h"

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#include <xmmintrin.h>
#define OPK_X86_FP 1
#else
#define OPK_X86_FP 0
#endif

namespace opk::rt {

ScopedNoDenormals::ScopedNoDenormals() noexcept {
#if OPK_X86_FP
    saved_ = static_cast<unsigned int>(_mm_getcsr());
    // Bit 6: denormals are zero (DAZ). Bit 15: flush to zero (FTZ).
    _mm_setcsr(saved_ | 0x8040u);
#endif
}

ScopedNoDenormals::~ScopedNoDenormals() noexcept {
#if OPK_X86_FP
    _mm_setcsr(saved_);
#endif
}

} // namespace opk::rt
