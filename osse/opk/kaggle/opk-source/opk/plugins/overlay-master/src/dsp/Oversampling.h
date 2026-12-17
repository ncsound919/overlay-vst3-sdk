#pragma once

// 4x polyphase FIR oversampler. JUCE-free replacement for
// juce::dsp::Oversampling in the exciter: windowed-sinc half-band-ish
// prototype, polyphase upsampling, full-tap downsampling, fixed latency.
// Real-time safe after prepare().

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace overlay::master::dsp {

class Oversampler4x {
  public:
    static constexpr int factor = 4;
    static constexpr int taps = 64;
    static constexpr int tapsPerPhase = taps / factor;

    void prepare(int maxBlockSize) {
        maxBlock_ = std::max(1, maxBlockSize);
        upL_.assign(static_cast<std::size_t>(maxBlock_ * factor), 0.0f);
        upR_.assign(static_cast<std::size_t>(maxBlock_ * factor), 0.0f);

        // Windowed-sinc low-pass at the base-rate Nyquist (0.125 of the 4x
        // rate), Hann-windowed, normalised to unity DC gain.
        constexpr double fc = 0.5 / static_cast<double>(factor);
        const int centre = (taps - 1) / 2;
        double sum = 0.0;
        for (int i = 0; i < taps; ++i) {
            const double x = static_cast<double>(i - centre);
            const double sinc = std::abs(x) < 1.0e-9 ? 1.0 : std::sin(2.0 * 3.141592653589793 * fc * x) /
                                                           (2.0 * 3.141592653589793 * fc * x);
            const double window = 0.5 - 0.5 * std::cos(2.0 * 3.141592653589793 * i / (taps - 1));
            kernel_[static_cast<std::size_t>(i)] = static_cast<float>(2.0 * fc * sinc * window);
            sum += kernel_[static_cast<std::size_t>(i)];
        }
        if (std::abs(sum) > 1.0e-12)
            for (auto& h : kernel_) h = static_cast<float>(h / sum);

        reset();
    }

    void reset() {
        upHistL_.fill(0.0f);
        upHistR_.fill(0.0f);
        downHistL_.fill(0.0f);
        downHistR_.fill(0.0f);
        upPos_ = 0;
        downPos_ = 0;
    }

    int latencySamples() const noexcept {
        // Up + down group delay, in base-rate samples.
        return static_cast<int>(std::lround(2.0 * (taps - 1) / (2.0 * factor)));
    }

    // Upsamples n frames into the internal 4x buffers. Returns 4*n.
    int upsample(const float* l, const float* r, int n) noexcept {
        for (int i = 0; i < n; ++i) {
            upHistL_[static_cast<std::size_t>(upPos_)] = l[i];
            upHistR_[static_cast<std::size_t>(upPos_)] = r[i];
            ++upPos_;
            if (upPos_ >= tapsPerPhase) upPos_ = 0;

            for (int p = 0; p < factor; ++p) {
                float accL = 0.0f;
                float accR = 0.0f;
                for (int k = 0; k < tapsPerPhase; ++k) {
                    int idx = upPos_ - 1 - k;
                    if (idx < 0) idx += tapsPerPhase;
                    const float h = kernel_[static_cast<std::size_t>(p + factor * k)];
                    accL += upHistL_[static_cast<std::size_t>(idx)] * h;
                    accR += upHistR_[static_cast<std::size_t>(idx)] * h;
                }
                upL_[static_cast<std::size_t>(i * factor + p)] = accL * factor;
                upR_[static_cast<std::size_t>(i * factor + p)] = accR * factor;
            }
        }
        return n * factor;
    }

    float* upLeft() noexcept { return upL_.data(); }
    float* upRight() noexcept { return upR_.data(); }

    // Downsamples n frames from the internal 4x buffers back to l/r.
    void downsample(float* l, float* r, int n) noexcept {
        for (int i = 0; i < n; ++i) {
            float accL = 0.0f;
            float accR = 0.0f;
            for (int j = 0; j < factor; ++j) {
                downHistL_[static_cast<std::size_t>(downPos_)] =
                    upL_[static_cast<std::size_t>(i * factor + j)];
                downHistR_[static_cast<std::size_t>(downPos_)] =
                    upR_[static_cast<std::size_t>(i * factor + j)];
                ++downPos_;
                if (downPos_ >= taps) downPos_ = 0;
            }
            for (int k = 0; k < taps; ++k) {
                int idx = downPos_ - 1 - k;
                if (idx < 0) idx += taps;
                const float h = kernel_[static_cast<std::size_t>(k)];
                accL += downHistL_[static_cast<std::size_t>(idx)] * h;
                accR += downHistR_[static_cast<std::size_t>(idx)] * h;
            }
            l[i] = accL;
            r[i] = accR;
        }
    }

  private:
    std::array<float, taps> kernel_ {};
    std::array<float, tapsPerPhase> upHistL_ {}, upHistR_ {};
    std::array<float, taps> downHistL_ {}, downHistR_ {};
    std::vector<float> upL_, upR_;
    int maxBlock_ { 1 };
    int upPos_ { 0 };
    int downPos_ { 0 };
};

} // namespace overlay::master::dsp
