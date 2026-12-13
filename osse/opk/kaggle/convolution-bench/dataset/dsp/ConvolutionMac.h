#pragma once

// Runtime-selected complex multiply-accumulate for the convolution tail.
//
//   SSE2 is the x64 baseline and always exists.
//   AVX2 lives in its own translation unit compiled with /arch:AVX2 and is
//   selected only when CPUID *and* XGETBV say the CPU and OS support it, so
//   the plugin never executes AVX2 on a machine that cannot run it.

namespace overlay::reverb::dsp {

using ComplexMacFn = void (*)(float* accRe, float* accIm, const float* windowRe,
                              const float* windowIm, const float* spectrumRe,
                              const float* spectrumIm, int bins) noexcept;

void complexMacScalar(float* accRe, float* accIm, const float* windowRe,
                      const float* windowIm, const float* spectrumRe,
                      const float* spectrumIm, int bins) noexcept;

void complexMacSse2(float* accRe, float* accIm, const float* windowRe,
                    const float* windowIm, const float* spectrumRe,
                    const float* spectrumIm, int bins) noexcept;

// Both channels in one pass: two independent dependency chains per bin.
using ComplexMac2Fn = void (*)(float* accRe0, float* accIm0, float* accRe1, float* accIm1,
                               const float* windowRe0, const float* windowIm0,
                               const float* spectrumRe0, const float* spectrumIm0,
                               const float* windowRe1, const float* windowIm1,
                               const float* spectrumRe1, const float* spectrumIm1,
                               int bins) noexcept;

void complexMac2Fallback(float* accRe0, float* accIm0, float* accRe1, float* accIm1,
                         const float* windowRe0, const float* windowIm0,
                         const float* spectrumRe0, const float* spectrumIm0,
                         const float* windowRe1, const float* windowIm1,
                         const float* spectrumRe1, const float* spectrumIm1,
                         int bins) noexcept;

#ifdef OVERLAY_HAVE_AVX2
void complexMacAvx2(float* accRe, float* accIm, const float* windowRe,
                    const float* windowIm, const float* spectrumRe,
                    const float* spectrumIm, int bins) noexcept;

void complexMac2Avx2(float* accRe0, float* accIm0, float* accRe1, float* accIm1,
                     const float* windowRe0, const float* windowIm0,
                     const float* spectrumRe0, const float* spectrumIm0,
                     const float* windowRe1, const float* windowIm1,
                     const float* spectrumRe1, const float* spectrumIm1,
                     int bins) noexcept;
#endif

bool cpuHasAvx2() noexcept;

} // namespace overlay::reverb::dsp
