#include "SampleSource.h"

#include <algorithm>
#include <cmath>

namespace romp {
namespace {
constexpr double kPi = 3.14159265358979323846;

// Normalised-cutoff windowed-sinc lowpass. `cutoff` is in cycles per sample
// (0.25 == half of Nyquist), so the same kernel anti-aliases every halving
// stage regardless of that stage's absolute rate.
std::vector<float> makeLowpass(double cutoff, int order) {
    const int taps = order + 1;
    const int delay = order / 2;
    std::vector<float> h(static_cast<std::size_t>(taps), 0.0f);

    double sum = 0.0;
    for (int m = 0; m < taps; ++m) {
        const double x = static_cast<double>(m - delay);
        const double sinc = (std::abs(x) < 1.0e-9)
                                ? 1.0
                                : std::sin(2.0 * kPi * cutoff * x) / (2.0 * kPi * cutoff * x);
        const double hann =
            0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(m) / static_cast<double>(taps - 1));
        const double v = sinc * hann;
        h[static_cast<std::size_t>(m)] = static_cast<float>(v);
        sum += v;
    }

    if (sum != 0.0) {
        for (auto& v : h) v = static_cast<float>(static_cast<double>(v) / sum);
    }
    return h;
}

void decimate(const AudioBuffer& in, AudioBuffer& out, const std::vector<float>& h, int factor) {
    const int taps = static_cast<int>(h.size());
    const int delay = (taps - 1) / 2;
    const int inN = in.getNumSamples();
    const int channels = in.getNumChannels();
    const int outN = inN / factor;

    out.setSize(channels, outN);
    out.clear();

    for (int ch = 0; ch < channels; ++ch) {
        const float* x = in.getReadPointer(ch);
        float* y = out.getWritePointer(ch);

        for (int j = 0; j < outN; ++j) {
            const int base = j * factor + delay;
            const int mStart = std::max(0, base - (inN - 1));
            const int mEnd = std::min(taps - 1, base);

            float acc = 0.0f;
            for (int m = mStart; m <= mEnd; ++m) acc += h[static_cast<std::size_t>(m)] * x[base - m];
            y[j] = acc;
        }
    }
}

float catmullRomAtLevel(const SampleSource& source, int level, int channel, double position) noexcept {
    const AudioBuffer& buf = source.levelBuffer(level);
    const int len = buf.getNumSamples();
    if (len <= 0) return 0.0f;

    const int i1 = static_cast<int>(std::floor(position));
    const float frac = static_cast<float>(position - static_cast<double>(i1));

    auto at = [&](int i) -> float {
        return (i < 0 || i >= len) ? 0.0f : buf.getSample(channel, i);
    };

    const float y0 = at(i1 - 1);
    const float y1 = at(i1);
    const float y2 = at(i1 + 1);
    const float y3 = at(i1 + 2);

    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);

    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}
} // namespace

void buildMipmaps(SampleSource& source, int maxExtraLevels) {
    source.mipLevels.clear();

    const int n = source.numSamples();
    if (n <= 0 || source.numChannels() <= 0 || maxExtraLevels <= 0) return;

    // Generation is O(N * taps) per level. Very long files get fewer levels
    // rather than none, so upward transposition still stays alias-free.
    int levels = maxExtraLevels;
    if (n > 44100 * 60) levels = std::min(levels, 2);
    else if (n > 44100 * 20) levels = std::min(levels, 3);

    const auto kernel = makeLowpass(0.25, 32);

    for (int k = 1; k <= levels; ++k) {
        const AudioBuffer& prev = source.levelBuffer(k - 1);
        if (prev.getNumSamples() < 64) break;

        AudioBuffer level;
        decimate(prev, level, kernel, 2);
        source.mipLevels.push_back(std::move(level));
    }
}

int SampleReader::levelForRate(double readRate) noexcept {
    if (readRate <= 1.0) return 0;
    // 2^k >= readRate keeps the level's band limit below the output Nyquist.
    // The epsilon stops an exact power of two from flickering a level up.
    return static_cast<int>(std::ceil(std::log2(readRate) - 1.0e-9));
}

float SampleReader::read(const SampleSource& source, int channel, double position,
                         double readRate) noexcept {
    const int maxLevel = source.numLevels() - 1;
    const int level = std::clamp(levelForRate(readRate), 0, maxLevel);

    if (level == 0) return catmullRomAtLevel(source, 0, channel, position);
    return catmullRomAtLevel(source, level, channel, position / std::ldexp(1.0, level));
}

} // namespace romp
