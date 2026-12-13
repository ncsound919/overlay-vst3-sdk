// Compiled with /arch:AVX2. Reached only through cpuHasAvx2() dispatch.
#include "ConvolutionMac.h"

#if (defined(_M_X64) || defined(__x86_64__)) && (defined(OVERLAY_HAVE_AVX2))
#include <immintrin.h>

namespace overlay::reverb::dsp {

void complexMacAvx2(float* accRe, float* accIm, const float* windowRe,
                    const float* windowIm, const float* spectrumRe,
                    const float* spectrumIm, int bins) noexcept
{
    int bin = 0;
    for (; bin + 8 <= bins; bin += 8) {
        const __m256 wr = _mm256_loadu_ps(windowRe + bin);
        const __m256 wi = _mm256_loadu_ps(windowIm + bin);
        const __m256 sr = _mm256_loadu_ps(spectrumRe + bin);
        const __m256 si = _mm256_loadu_ps(spectrumIm + bin);

        const __m256 ar = _mm256_loadu_ps(accRe + bin);
        const __m256 ai = _mm256_loadu_ps(accIm + bin);

#if defined(__FMA__) || defined(_MSC_VER)
        // FMA: fewer instructions and one rounding per term.
        __m256 re = _mm256_fmadd_ps(wr, sr, ar);
        re = _mm256_fnmadd_ps(wi, si, re);
        __m256 im = _mm256_fmadd_ps(wr, si, ai);
        im = _mm256_fmadd_ps(wi, sr, im);
        _mm256_storeu_ps(accRe + bin, re);
        _mm256_storeu_ps(accIm + bin, im);
#else
        _mm256_storeu_ps(accRe + bin,
                         _mm256_add_ps(ar, _mm256_sub_ps(_mm256_mul_ps(wr, sr),
                                                        _mm256_mul_ps(wi, si))));
        _mm256_storeu_ps(accIm + bin,
                         _mm256_add_ps(ai, _mm256_add_ps(_mm256_mul_ps(wr, si),
                                                        _mm256_mul_ps(wi, sr))));
#endif
    }
    // Tail (bins is B+1, rarely a multiple of 8).
    complexMacScalar(accRe + bin, accIm + bin, windowRe + bin, windowIm + bin,
                     spectrumRe + bin, spectrumIm + bin, bins - bin);

    _mm256_zeroupper();
}

void complexMac2Avx2(float* accRe0, float* accIm0, float* accRe1, float* accIm1,
                     const float* windowRe0, const float* windowIm0,
                     const float* spectrumRe0, const float* spectrumIm0,
                     const float* windowRe1, const float* windowIm1,
                     const float* spectrumRe1, const float* spectrumIm1,
                     int bins) noexcept
{
    int bin = 0;
    for (; bin + 8 <= bins; bin += 8) {
        const __m256 wr0 = _mm256_loadu_ps(windowRe0 + bin);
        const __m256 wi0 = _mm256_loadu_ps(windowIm0 + bin);
        const __m256 sr0 = _mm256_loadu_ps(spectrumRe0 + bin);
        const __m256 si0 = _mm256_loadu_ps(spectrumIm0 + bin);

        const __m256 wr1 = _mm256_loadu_ps(windowRe1 + bin);
        const __m256 wi1 = _mm256_loadu_ps(windowIm1 + bin);
        const __m256 sr1 = _mm256_loadu_ps(spectrumRe1 + bin);
        const __m256 si1 = _mm256_loadu_ps(spectrumIm1 + bin);

        const __m256 ar0 = _mm256_loadu_ps(accRe0 + bin);
        const __m256 ai0 = _mm256_loadu_ps(accIm0 + bin);
        const __m256 ar1 = _mm256_loadu_ps(accRe1 + bin);
        const __m256 ai1 = _mm256_loadu_ps(accIm1 + bin);

        // Two independent chains hide FMA latency.
        __m256 re0 = _mm256_fmadd_ps(wr0, sr0, ar0);
        re0 = _mm256_fnmadd_ps(wi0, si0, re0);
        __m256 im0 = _mm256_fmadd_ps(wr0, si0, ai0);
        im0 = _mm256_fmadd_ps(wi0, sr0, im0);

        __m256 re1 = _mm256_fmadd_ps(wr1, sr1, ar1);
        re1 = _mm256_fnmadd_ps(wi1, si1, re1);
        __m256 im1 = _mm256_fmadd_ps(wr1, si1, ai1);
        im1 = _mm256_fmadd_ps(wi1, sr1, im1);

        _mm256_storeu_ps(accRe0 + bin, re0);
        _mm256_storeu_ps(accIm0 + bin, im0);
        _mm256_storeu_ps(accRe1 + bin, re1);
        _mm256_storeu_ps(accIm1 + bin, im1);
    }

    for (; bin < bins; ++bin) {
        const float wr0 = windowRe0[bin];
        const float wi0 = windowIm0[bin];
        accRe0[bin] += wr0 * spectrumRe0[bin] - wi0 * spectrumIm0[bin];
        accIm0[bin] += wr0 * spectrumIm0[bin] + wi0 * spectrumRe0[bin];

        const float wr1 = windowRe1[bin];
        const float wi1 = windowIm1[bin];
        accRe1[bin] += wr1 * spectrumRe1[bin] - wi1 * spectrumIm1[bin];
        accIm1[bin] += wr1 * spectrumIm1[bin] + wi1 * spectrumRe1[bin];
    }

    _mm256_zeroupper();
}

} // namespace overlay::reverb::dsp
#endif
