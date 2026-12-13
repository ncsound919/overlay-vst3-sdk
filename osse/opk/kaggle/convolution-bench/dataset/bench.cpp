// Self-contained benchmark for OPK's zero-latency partitioned convolution.
// Compiles on Linux with only the dsp headers - no OPK core, no Catch2.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

#include "dsp/Convolution.h"

namespace {

float noise(unsigned& seed)
{
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>(seed >> 9) / static_cast<float>(1 << 23) - 1.0f;
}

} // namespace

int main()
{
    using overlay::reverb::dsp::Convolution;

    constexpr int kSampleRate = 48000;
    constexpr int kIrFrames = 57600; // 1.2 s
    constexpr int kBlockSize = 256;
    constexpr int kAudioSeconds = 30;

    Convolution convolution;
    convolution.prepare(256);

    std::vector<float> irLeft(kIrFrames);
    std::vector<float> irRight(kIrFrames);
    unsigned seed = 12345u;
    for (int i = 0; i < kIrFrames; ++i) {
        const float decay = std::exp(-static_cast<float>(i) / 12000.0f);
        irLeft[static_cast<std::size_t>(i)] = noise(seed) * decay;
        irRight[static_cast<std::size_t>(i)] = noise(seed) * decay * 0.9f;
    }
    convolution.loadIr(irLeft.data(), irRight.data(), kIrFrames, true, false);

    const int blocks = (kSampleRate * kAudioSeconds) / kBlockSize;
    std::vector<float> audioLeft(kBlockSize);
    std::vector<float> audioRight(kBlockSize);

    double peak = 0.0;
    double checksum = 0.0;
    const auto start = std::chrono::steady_clock::now();
    for (int block = 0; block < blocks; ++block) {
        for (int i = 0; i < kBlockSize; ++i) {
            audioLeft[static_cast<std::size_t>(i)] = noise(seed) * 0.2f;
            audioRight[static_cast<std::size_t>(i)] = noise(seed) * 0.2f;
        }
        convolution.process(audioLeft.data(), audioRight.data(), kBlockSize);
        for (int i = 0; i < kBlockSize; ++i) {
            const double l = audioLeft[static_cast<std::size_t>(i)];
            const double r = audioRight[static_cast<std::size_t>(i)];
            if (!std::isfinite(l) || !std::isfinite(r)) {
                std::printf("NONFINITE at block %d\n", block);
                return 1;
            }
            peak = std::max(peak, std::max(std::fabs(l), std::fabs(r)));
            checksum += l + r;
        }
    }
    const auto end = std::chrono::steady_clock::now();

    const double seconds = std::chrono::duration<double>(end - start).count();
    const double realtime = static_cast<double>(kAudioSeconds) / seconds;
    std::printf("rendered %d s in %.3f s (%.1fx realtime), peak %.4f, checksum %.3f\n",
                kAudioSeconds, seconds, realtime, peak, checksum);
    return peak > 0.0 ? 0 : 1;
}
