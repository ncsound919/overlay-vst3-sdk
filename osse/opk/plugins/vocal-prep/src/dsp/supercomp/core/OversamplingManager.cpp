#include "OversamplingManager.h"

#include <algorithm>
#include <cmath>

namespace supercomp::dsp {

namespace {
constexpr double kPi = 3.14159265358979323846;

// Modified Bessel I0 approximation (Abramowitz & Stegun / Cephes-style polynomial).
double besselI0(double x) {
    const double ax = std::abs(x);
    if (ax < 3.75) {
        const double y = (x / 3.75) * (x / 3.75);
        return 1.0 + y * (3.5156229 + y * (3.0899424 + y * (1.2067492
             + y * (0.2659732 + y * (0.0360768 + y * 0.0045813)))));
    }
    const double y = 3.75 / ax;
    return (std::exp(ax) / std::sqrt(ax))
         * (0.39894228 + y * (0.01328592 + y * (0.00225319
         + y * (-0.00157565 + y * (0.00916281 + y * (-0.02057706
         + y * (0.02635537 + y * (-0.01647633 + y * 0.00392377))))))));
}

void designHalfband17(std::array<float, 17>& coeff) {
    // Kaiser-windowed sinc halfband lowpass for 2x oversampling.
    // Cutoff at 0.5 * Nyquist_stage = pi/2, normalized sinc: sin(pi*x/2)/(pi*x)
    constexpr int N = 17;
    constexpr int M = (N - 1) / 2; // 8
    constexpr double beta = 6.0;   // ~-63dB stopband, good foundation quality
    const double i0Beta = besselI0(beta);
    double sum = 0.0;
    for (int n = 0; n < N; ++n) {
        const int k = n - M;
        double sinc;
        if (k == 0) sinc = 0.5; // cutoff/pi = 0.5
        else sinc = std::sin(kPi * 0.5 * k) / (kPi * k);
        const double t = static_cast<double>(k) / static_cast<double>(M);
        const double w = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - t * t))) / i0Beta;
        const double c = sinc * w;
        coeff[static_cast<size_t>(n)] = static_cast<float>(c);
        sum += c;
    }
    // Normalize DC gain to 1.0
    const float inv = static_cast<float>(1.0 / sum);
    for (float& c : coeff) c *= inv;
}
} // namespace

void OversamplingManager::prepare(const ProcessSpec& spec, OversamplingMode mode) {
    spec_ = spec;
    mode_ = mode;
    const int maxBlock = std::max(1, spec.maximumBlockSize);
    upBufferSize_ = maxBlock * 4;
    for (int ch = 0; ch < kMaxChannels; ++ch) {
        up2_[ch].assign(static_cast<size_t>(maxBlock * 2), 0.0f);
        up4_[ch].assign(static_cast<size_t>(maxBlock * 4), 0.0f);
    }
    configure();
    reset();
}

void OversamplingManager::configure() {
    std::array<float, 17> coeff{};
    designHalfband17(coeff);
    for (int ch = 0; ch < kMaxChannels; ++ch) {
        for (int s = 0; s < 2; ++s) {
            stages_[ch][s].coeff = coeff;
            stages_[ch][s].zUp.fill(0.0f);
            stages_[ch][s].zDown.fill(0.0f);
        }
    }
    const int d = (Stage::kTaps - 1) / 2; // 8 at stage rate
    if (mode_ == OversamplingMode::X2) {
        latencySamples_ = d; // up (8 @ 2x) + down (8 @ 2x) = 8 base samples
    } else if (mode_ == OversamplingMode::X4) {
        latencySamples_ = d + d / 2; // up (8@2x + 8@4x) + down (8@2x + 8@4x) = 12 base samples
    } else {
        latencySamples_ = 0;
    }
}

void OversamplingManager::reset() noexcept {
    for (int ch = 0; ch < kMaxChannels; ++ch) {
        for (int s = 0; s < 2; ++s) {
            stages_[ch][s].zUp.fill(0.0f);
            stages_[ch][s].zDown.fill(0.0f);
        }
        std::fill(up2_[ch].begin(), up2_[ch].end(), 0.0f);
        std::fill(up4_[ch].begin(), up4_[ch].end(), 0.0f);
    }
}

void OversamplingManager::setMode(OversamplingMode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    configure();
    reset();
}

int OversamplingManager::factor() const noexcept {
    switch (mode_) {
        case OversamplingMode::X2: return 2;
        case OversamplingMode::X4: return 4;
        case OversamplingMode::None: default: return 1;
    }
}

float OversamplingManager::applyFir(Stage& s, float x, std::array<float, Stage::kTaps>& z) noexcept {
    for (int i = Stage::kTaps - 1; i > 0; --i) z[static_cast<size_t>(i)] = z[static_cast<size_t>(i - 1)];
    z[0] = x;
    float acc = 0.0f;
    for (int i = 0; i < Stage::kTaps; ++i) acc += s.coeff[static_cast<size_t>(i)] * z[static_cast<size_t>(i)];
    return acc;
}

float* OversamplingManager::upBuffer(int channel) noexcept {
    if (channel < 0 || channel >= kMaxChannels) return nullptr;
    if (mode_ == OversamplingMode::X4) return up4_[channel].data();
    return up2_[channel].data();
}

float* OversamplingManager::upsample(int channel, const float* input, int numSamples, int& outNum) noexcept {
    outNum = numSamples * factor();
    if (channel < 0 || channel >= kMaxChannels || input == nullptr || numSamples <= 0) return nullptr;
    if (mode_ == OversamplingMode::None) {
        for (int i = 0; i < numSamples && i < static_cast<int>(up2_[channel].size()); ++i)
            up2_[channel][static_cast<size_t>(i)] = input[i];
        outNum = numSamples;
        return up2_[channel].data();
    }

    // Stage 0: 1x -> 2x (zero-stuff, filter, gain*2)
    auto& s0 = stages_[channel][0];
    const int n2 = numSamples * 2;
    for (int i = 0; i < numSamples && (i * 2 + 1) < static_cast<int>(up2_[channel].size()); ++i) {
        const float a = applyFir(s0, input[i], s0.zUp);
        const float b = applyFir(s0, 0.0f, s0.zUp);
        up2_[channel][static_cast<size_t>(i * 2)] = a * 2.0f;
        up2_[channel][static_cast<size_t>(i * 2 + 1)] = b * 2.0f;
    }

    if (mode_ == OversamplingMode::X2) {
        outNum = n2;
        return up2_[channel].data();
    }

    // Stage 1: 2x -> 4x
    auto& s1 = stages_[channel][1];
    const int n4 = n2 * 2;
    for (int i = 0; i < n2 && (i * 2 + 1) < static_cast<int>(up4_[channel].size()); ++i) {
        const float in = up2_[channel][static_cast<size_t>(i)];
        const float a = applyFir(s1, in, s1.zUp);
        const float b = applyFir(s1, 0.0f, s1.zUp);
        up4_[channel][static_cast<size_t>(i * 2)] = a * 2.0f;
        up4_[channel][static_cast<size_t>(i * 2 + 1)] = b * 2.0f;
    }
    outNum = n4;
    return up4_[channel].data();
}

void OversamplingManager::downsample(int channel, const float* upInput, int numUpSamples, float* output) noexcept {
    if (channel < 0 || channel >= kMaxChannels || upInput == nullptr || output == nullptr || numUpSamples <= 0) return;
    if (mode_ == OversamplingMode::None) {
        for (int i = 0; i < numUpSamples; ++i) output[i] = upInput[i];
        return;
    }

    if (mode_ == OversamplingMode::X2) {
        auto& s0 = stages_[channel][0];
        const int nOut = numUpSamples / 2;
        for (int i = 0; i < nOut; ++i) {
            // Filter every sample, decimate by 2 (phase 0).
            output[i] = applyFir(s0, upInput[i * 2], s0.zDown);
            (void)applyFir(s0, upInput[i * 2 + 1], s0.zDown);
        }
        return;
    }

    // X4: 4x->2x into up2_, then 2x->1x into output.
    auto& s1 = stages_[channel][1];
    const int n2 = numUpSamples / 2;
    for (int i = 0; i < n2 && i < static_cast<int>(up2_[channel].size()); ++i) {
        up2_[channel][static_cast<size_t>(i)] = applyFir(s1, upInput[i * 2], s1.zDown);
        (void)applyFir(s1, upInput[i * 2 + 1], s1.zDown);
    }
    auto& s0 = stages_[channel][0];
    const int nOut = n2 / 2;
    for (int i = 0; i < nOut; ++i) {
        output[i] = applyFir(s0, up2_[channel][static_cast<size_t>(i * 2)], s0.zDown);
        (void)applyFir(s0, up2_[channel][static_cast<size_t>(i * 2 + 1)], s0.zDown);
    }
}

} // namespace supercomp::dsp
