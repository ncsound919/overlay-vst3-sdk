#include "ConvolutionMac.h"

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#include <emmintrin.h>
#define OVERLAY_X86 1
#else
#define OVERLAY_X86 0
#endif

#if defined(_MSC_VER) && OVERLAY_X86
#include <intrin.h>
#endif

namespace overlay::reverb::dsp {

void complexMacScalar(float* accRe, float* accIm, const float* windowRe,
                      const float* windowIm, const float* spectrumRe,
                      const float* spectrumIm, int bins) noexcept
{
    for (int bin = 0; bin < bins; ++bin) {
        const float wr = windowRe[bin];
        const float wi = windowIm[bin];
        const float sr = spectrumRe[bin];
        const float si = spectrumIm[bin];
        accRe[bin] += wr * sr - wi * si;
        accIm[bin] += wr * si + wi * sr;
    }
}

void complexMacSse2(float* accRe, float* accIm, const float* windowRe,
                    const float* windowIm, const float* spectrumRe,
                    const float* spectrumIm, int bins) noexcept
{
    int bin = 0;
#if OVERLAY_X86
    for (; bin + 4 <= bins; bin += 4) {
        const __m128 wr = _mm_loadu_ps(windowRe + bin);
        const __m128 wi = _mm_loadu_ps(windowIm + bin);
        const __m128 sr = _mm_loadu_ps(spectrumRe + bin);
        const __m128 si = _mm_loadu_ps(spectrumIm + bin);

        const __m128 ar = _mm_loadu_ps(accRe + bin);
        const __m128 ai = _mm_loadu_ps(accIm + bin);

        _mm_storeu_ps(accRe + bin,
                      _mm_add_ps(ar, _mm_sub_ps(_mm_mul_ps(wr, sr), _mm_mul_ps(wi, si))));
        _mm_storeu_ps(accIm + bin,
                      _mm_add_ps(ai, _mm_add_ps(_mm_mul_ps(wr, si), _mm_mul_ps(wi, sr))));
    }
#endif
    complexMacScalar(accRe + bin, accIm + bin, windowRe + bin, windowIm + bin,
                     spectrumRe + bin, spectrumIm + bin, bins - bin);
}

void complexMac2Fallback(float* accRe0, float* accIm0, float* accRe1, float* accIm1,
                         const float* windowRe0, const float* windowIm0,
                         const float* spectrumRe0, const float* spectrumIm0,
                         const float* windowRe1, const float* windowIm1,
                         const float* spectrumRe1, const float* spectrumIm1,
                         int bins) noexcept
{
    complexMacSse2(accRe0, accIm0, windowRe0, windowIm0, spectrumRe0, spectrumIm0, bins);
    complexMacSse2(accRe1, accIm1, windowRe1, windowIm1, spectrumRe1, spectrumIm1, bins);
}

bool cpuHasAvx2() noexcept
{
#if OVERLAY_X86
#if defined(_MSC_VER)
    int info[4] = {};
    __cpuid(info, 0);
    if (info[0] < 7) return false;
    __cpuid(info, 1);
    const bool osxsave = (info[2] & (1 << 27)) != 0;
    const bool avx = (info[2] & (1 << 28)) != 0;
    if (!osxsave || !avx) return false;
    if ((_xgetbv(0) & 0x6) != 0x6) return false; // XMM + YMM state enabled by the OS
    __cpuidex(info, 7, 0);
    return (info[1] & (1 << 5)) != 0; // AVX2
#elif defined(__GNUC__) || defined(__clang__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2");
#else
    return false;
#endif
#else
    return false;
#endif
}

} // namespace overlay::reverb::dsp
