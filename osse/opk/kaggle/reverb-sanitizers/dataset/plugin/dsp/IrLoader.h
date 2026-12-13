#pragma once

// Impulse-response file loading without a framework: RIFF/WAVE decoding
// (PCM 8/16/24/32, float 32/64, WAVE_FORMAT_EXTENSIBLE) and a windowed-sinc
// resampler to the host rate. Message thread only.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "Fft.h"

namespace overlay::reverb::dsp {

struct IrFile {
    std::vector<float> left;
    std::vector<float> right;
    double sampleRate = 48000.0;

    int frames() const noexcept { return static_cast<int>(left.size()); }
    bool ok() const noexcept { return !left.empty(); }
};

namespace detail {

inline std::uint16_t le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

inline std::uint32_t le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

} // namespace detail

// Windowed-sinc resampler (Hann window, 16 taps per side). Offline quality
// is fine here: IRs are loaded on the message thread.
inline std::vector<float> resample(const std::vector<float>& input, double inputRate,
                                  double outputRate) {
    if (input.empty() || inputRate <= 0.0 || outputRate <= 0.0 ||
        std::abs(inputRate - outputRate) < 1.0e-6) {
        return input;
    }

    const std::size_t outputSize = static_cast<std::size_t>(
        std::max<std::int64_t>(1, std::llround(static_cast<double>(input.size()) * outputRate /
                                              inputRate)));
    std::vector<float> output(outputSize, 0.0f);

    const double step = inputRate / outputRate;
    constexpr int kRadius = 16;

    for (std::size_t i = 0; i < outputSize; ++i) {
        const double position = static_cast<double>(i) * step;
        const int center = static_cast<int>(std::floor(position));
        const double fraction = position - static_cast<double>(center);

        double accumulator = 0.0;
        double weightSum = 0.0;

        for (int j = -kRadius + 1; j <= kRadius; ++j) {
            const int index = center + j;
            if (index < 0 || index >= static_cast<int>(input.size())) continue;

            const double x = static_cast<double>(j) - fraction;
            const double sinc =
                std::abs(x) < 1.0e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x);
            const double window = 0.5 + 0.5 * std::cos(kPi * x / static_cast<double>(kRadius));
            const double weight = sinc * window;

            accumulator += static_cast<double>(input[static_cast<std::size_t>(index)]) * weight;
            weightSum += weight;
        }

        output[i] = weightSum > 1.0e-9 ? static_cast<float>(accumulator / weightSum) : 0.0f;
    }

    return output;
}

// Decodes a RIFF/WAVE file. Returns an empty IrFile on any failure.
inline IrFile loadWav(const std::string& path) {
    IrFile result;

    std::ifstream stream(path, std::ios::binary);
    if (!stream) return result;

    std::vector<std::uint8_t> fmt;
    std::vector<std::uint8_t> data;

    char header[12] = {};
    stream.read(header, 12);
    if (!stream || std::memcmp(header, "RIFF", 4) != 0 || std::memcmp(header + 8, "WAVE", 4) != 0) {
        return result;
    }

    while (stream) {
        char id[4] = {};
        std::uint8_t sizeBytes[4] = {};
        stream.read(id, 4);
        stream.read(reinterpret_cast<char*>(sizeBytes), 4);
        if (!stream) break;

        const std::uint32_t size = detail::le32(sizeBytes);

        if (std::memcmp(id, "fmt ", 4) == 0) {
            fmt.resize(size);
            stream.read(reinterpret_cast<char*>(fmt.data()), size);
        } else if (std::memcmp(id, "data", 4) == 0) {
            data.resize(size);
            stream.read(reinterpret_cast<char*>(data.data()), size);
        } else {
            stream.seekg(size, std::ios::cur);
        }

        if ((size & 1u) != 0) stream.seekg(1, std::ios::cur);
    }

    if (fmt.size() < 16 || data.empty()) return result;

    std::uint16_t format = detail::le16(fmt.data());
    const int channels = detail::le16(fmt.data() + 2);
    const std::uint32_t sampleRate = detail::le32(fmt.data() + 4);
    const int bits = detail::le16(fmt.data() + 14);

    if (format == 0xFFFE && fmt.size() >= 40) format = detail::le16(fmt.data() + 24);

    if (channels < 1 || sampleRate == 0 || bits < 8) return result;

    const bool isFloat = format == 3;
    const bool isPcm = format == 1;
    if (!isFloat && !isPcm) return result;

    const int bytesPerSample = bits / 8;
    const std::size_t frameBytes =
        static_cast<std::size_t>(bytesPerSample) * static_cast<std::size_t>(channels);
    if (frameBytes == 0) return result;

    std::size_t frames = data.size() / frameBytes;
    constexpr std::size_t kMaxFrames = 1u << 24;
    frames = std::min(frames, kMaxFrames);
    if (frames == 0) return result;

    result.left.resize(frames);
    result.right.resize(frames);
    result.sampleRate = static_cast<double>(sampleRate);

    const std::uint8_t* cursor = data.data();

    auto decode = [&](const std::uint8_t* p) -> float {
        if (isFloat) {
            if (bits == 32) {
                float value = 0.0f;
                std::memcpy(&value, p, sizeof(value));
                return value;
            }
            if (bits == 64) {
                double value = 0.0;
                std::memcpy(&value, p, sizeof(value));
                return static_cast<float>(value);
            }
            return 0.0f;
        }
        switch (bits) {
            case 8:
                return (static_cast<float>(p[0]) - 128.0f) / 128.0f;
            case 16: {
                const std::int16_t value = static_cast<std::int16_t>(detail::le16(p));
                return static_cast<float>(value) / 32768.0f;
            }
            case 24: {
                std::int32_t value = static_cast<std::int32_t>(p[0]) |
                                     (static_cast<std::int32_t>(p[1]) << 8) |
                                     (static_cast<std::int32_t>(p[2]) << 16);
                if ((value & 0x800000) != 0) value |= ~0xFFFFFF;
                return static_cast<float>(value) / 8388608.0f;
            }
            case 32: {
                const std::int32_t value = static_cast<std::int32_t>(detail::le32(p));
                return static_cast<float>(value) / 2147483648.0f;
            }
            default:
                return 0.0f;
        }
    };

    for (std::size_t frame = 0; frame < frames; ++frame) {
        const std::uint8_t* frameStart = cursor + frame * frameBytes;
        const float left = decode(frameStart);
        const float right = channels > 1 ? decode(frameStart + bytesPerSample) : left;
        result.left[frame] = left;
        result.right[frame] = right;
    }

    return result;
}

} // namespace overlay::reverb::dsp
