#pragma once

#include <vector>
#include <cmath>
#include <complex>
#include <utility>

namespace supalevel::dsp
{
    // ---------------------------------------------------------------------
    // Shared STFT geometry. These live here because they describe the size of
    // the transform this header implements; every other module derives its
    // array sizes from them.
    //
    //   kFftSize 1024 / kHopSize 256 -> 75 % overlap, periodic Hann applied on
    //   both analysis and synthesis. For a periodic Hann at 75 % overlap the
    //   sum of w^2 over one full overlap set is the exact constant 1.5 (see
    //   hannOverlapAddScale, which measures it rather than assuming it).
    // ---------------------------------------------------------------------
    inline constexpr int kFftSize  = 1024;
    inline constexpr int kHopSize  = 256;
    inline constexpr int kNumBins  = kFftSize / 2 + 1;   // 513
    inline constexpr int kNumBands = 24;

    /** Fills window[0..size) with a periodic Hann window (a.k.a. DFT-even). */
    void fillPeriodicHannWindow (double* window, int size);

    /** 1 / (sum of w^2 over a full overlap set) for the given size/hop. */
    double hannOverlapAddScale (int size, int hop);

    class Fft
    {
    public:
        explicit Fft(size_t size = 1024)
            : n(size), levels(static_cast<size_t>(std::log2(size)))
        {
            cosTable.resize(n / 2);
            sinTable.resize(n / 2);
            for (size_t i = 0; i < n / 2; ++i)
            {
                cosTable[i] = std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(n));
                sinTable[i] = std::sin(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(n));
            }

            bitRev.resize(n);
            for (size_t i = 0; i < n; ++i)
            {
                size_t r = 0;
                for (size_t j = 0; j < levels; ++j)
                    r = (r << 1) | ((i >> j) & 1);
                bitRev[i] = r;
            }
        }

        void forward(double* re, double* im) const
        {
            transform(re, im);
        }

        void inverse(double* re, double* im) const
        {
            transform(im, re);
            const double inv = 1.0 / static_cast<double>(n);
            for (size_t i = 0; i < n; ++i)
            {
                re[i] *= inv;
                im[i] *= inv;
            }
        }

    private:
        void transform(double* re, double* im) const
        {
            for (size_t i = 0; i < n; ++i)
            {
                size_t j = bitRev[i];
                if (j > i)
                {
                    std::swap(re[i], re[j]);
                    std::swap(im[i], im[j]);
                }
            }

            for (size_t size = 2; size <= n; size *= 2)
            {
                const size_t half = size / 2;
                const size_t step = n / size;
                for (size_t i = 0; i < n; i += size)
                {
                    for (size_t j = i, k = 0; j < i + half; ++j, k += step)
                    {
                        const size_t l = j + half;
                        const double tpre = re[l] * cosTable[k] + im[l] * sinTable[k];
                        const double tpim = -re[l] * sinTable[k] + im[l] * cosTable[k];
                        re[l] = re[j] - tpre;
                        im[l] = im[j] - tpim;
                        re[j] += tpre;
                        im[j] += tpim;
                    }
                }
            }
        }

        size_t n {};
        size_t levels {};
        std::vector<double> cosTable;
        std::vector<double> sinTable;
        std::vector<size_t> bitRev;
    };
}
