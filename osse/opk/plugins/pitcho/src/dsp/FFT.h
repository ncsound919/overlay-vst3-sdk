// FFT.h - small, dependency-free radix-2 FFT (split re/im, in place).
#pragma once
#include <cassert>
#include <cmath>
#include <utility>
#include <vector>

namespace pitcho {

inline constexpr double kPi    = 3.14159265358979323846;
inline constexpr double kTwoPi = 6.28318530717958647692;

class FFT {
public:
    FFT() = default;
    explicit FFT(int n) { init(n); }

    void init(int n)
    {
        assert(n >= 2 && (n & (n - 1)) == 0);
        size_ = n;
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        rev_.assign((size_t) n, 0);
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev_[(size_t) i] = r;
        }
        cos_.resize((size_t) n / 2);
        sin_.resize((size_t) n / 2);
        for (int k = 0; k < n / 2; ++k) {
            const double a = -kTwoPi * k / n;
            cos_[(size_t) k] = (float) std::cos(a);
            sin_[(size_t) k] = (float) std::sin(a);
        }
    }

    int size() const { return size_; }

    // X[k] = sum_n x[n] e^{-i 2 pi k n / N}   (unnormalised)
    void forward(float* re, float* im) const
    {
        for (int i = 0; i < size_; ++i) {
            const int j = rev_[(size_t) i];
            if (j > i) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        }
        for (int len = 2; len <= size_; len <<= 1) {
            const int half = len >> 1, step = size_ / len;
            for (int i = 0; i < size_; i += len) {
                for (int j = 0; j < half; ++j) {
                    const float wr = cos_[(size_t) (j * step)], wi = sin_[(size_t) (j * step)];
                    const int a = i + j, b = a + half;
                    const float tr = re[b] * wr - im[b] * wi;
                    const float ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr;        im[a] += ti;
                }
            }
        }
    }

    // Unnormalised inverse; caller scales by 1/N.
    void inverse(float* re, float* im) const { forward(im, re); }

private:
    int size_ = 0;
    std::vector<int> rev_;
    std::vector<float> cos_, sin_;
};

} // namespace pitcho
