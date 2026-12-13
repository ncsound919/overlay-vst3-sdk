#pragma once

// Iterative radix-2 complex FFT used by the convolution engine. Setup-time
// allocation only: prepare() sizes the tables, transform() is allocation-free.

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <utility>
#include <vector>

namespace overlay::retrocolor::dsp {

// Float precision: the convolution tail is a reverb, and half the memory
// traffic of double is a measurable win in the hot loop.
using Complex = std::complex<float>;

inline constexpr float kPi = 3.14159265358979323846f;

class Fft {
  public:
    void prepare(int size) {
        size_ = size >= 2 ? size : 2;
        twiddles_.resize(static_cast<std::size_t>(size_ / 2));
        for (int i = 0; i < size_ / 2; ++i) {
            const double angle =
                -2.0 * static_cast<double>(kPi) * static_cast<double>(i) /
                static_cast<double>(size_);
            twiddles_[static_cast<std::size_t>(i)] =
                Complex(static_cast<float>(std::cos(angle)),
                        static_cast<float>(std::sin(angle)));
        }

        bitReverse_.resize(static_cast<std::size_t>(size_));
        int bits = 0;
        while ((1 << bits) < size_) ++bits;
        for (int i = 0; i < size_; ++i) {
            int reversed = 0;
            for (int b = 0; b < bits; ++b) {
                if ((i & (1 << b)) != 0) reversed |= 1 << (bits - 1 - b);
            }
            bitReverse_[static_cast<std::size_t>(i)] = reversed;
        }
    }

    int size() const noexcept { return size_; }

    void forward(Complex* data) const noexcept { transform(data); }

    void inverse(Complex* data) const noexcept {
        for (int i = 0; i < size_; ++i) data[i] = std::conj(data[i]);
        transform(data);
        const float scale = 1.0f / static_cast<float>(size_);
        for (int i = 0; i < size_; ++i) data[i] = std::conj(data[i]) * scale;
    }

  private:
    void transform(Complex* data) const noexcept {
        for (int i = 0; i < size_; ++i) {
            const int j = bitReverse_[static_cast<std::size_t>(i)];
            if (i < j) std::swap(data[i], data[j]);
        }

        for (int len = 2; len <= size_; len <<= 1) {
            const int half = len >> 1;
            const int step = size_ / len;
            for (int start = 0; start < size_; start += len) {
                for (int j = 0; j < half; ++j) {
                    const Complex w = twiddles_[static_cast<std::size_t>(j * step)];
                    const Complex u = data[start + j];
                    const Complex v = data[start + j + half] * w;
                    data[start + j] = u + v;
                    data[start + j + half] = u - v;
                }
            }
        }
    }

    int size_ = 0;
    std::vector<Complex> twiddles_;
    std::vector<int> bitReverse_;
};

} // namespace overlay::reverb::dsp
