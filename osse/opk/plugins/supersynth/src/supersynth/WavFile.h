#pragma once
// Minimal RIFF/WAVE reader (PCM 8/16/24/32-bit and IEEE float), used by the
// drum-kit engines. Message thread only.

#include <cstdint>
#include <cstring>
#include <vector>

#include "Support.h"

namespace ss {

struct WavData {
    std::vector<float> samples; // interleaved
    int numChannels = 0;
    double sampleRate = 44100.0;
    int numFrames = 0;

    float mono(std::size_t frame) const {
        if (numChannels <= 0 || frame >= static_cast<std::size_t>(numFrames)) return 0.0f;
        const std::size_t base = frame * static_cast<std::size_t>(numChannels);
        if (numChannels == 1) return samples[base];
        return 0.5f * (samples[base] + samples[base + 1]);
    }
};

inline bool readWavFile(const File& file, WavData& out) {
    std::vector<std::uint8_t> bytes;
    if (!file.existsAsFile() || !file.loadFileAsData(bytes) || bytes.size() < 44) return false;
    auto readU32 = [&](std::size_t pos) -> std::uint32_t {
        if (pos + 4 > bytes.size()) return 0;
        return static_cast<std::uint32_t>(bytes[pos]) |
               (static_cast<std::uint32_t>(bytes[pos + 1]) << 8) |
               (static_cast<std::uint32_t>(bytes[pos + 2]) << 16) |
               (static_cast<std::uint32_t>(bytes[pos + 3]) << 24);
    };
    auto readU16 = [&](std::size_t pos) -> std::uint16_t {
        if (pos + 2 > bytes.size()) return 0;
        return static_cast<std::uint16_t>(bytes[pos] | (bytes[pos + 1] << 8));
    };
    if (std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
        return false;

    int format = 0;
    int channels = 0;
    int bits = 0;
    double sampleRate = 44100.0;
    std::size_t dataOffset = 0;
    std::size_t dataSize = 0;

    std::size_t pos = 12;
    while (pos + 8 <= bytes.size()) {
        char chunkId[5] = {};
        std::memcpy(chunkId, bytes.data() + pos, 4);
        const std::uint32_t chunkSize = readU32(pos + 4);
        const std::size_t chunkData = pos + 8;
        if (std::memcmp(chunkId, "fmt ", 4) == 0 && chunkData + 16 <= bytes.size()) {
            format = readU16(chunkData);
            channels = readU16(chunkData + 2);
            sampleRate = static_cast<double>(readU32(chunkData + 4));
            bits = readU16(chunkData + 14);
            if (format == 0xFFFE && chunkData + 26 <= bytes.size())
                format = readU16(chunkData + 24); // WAVE_FORMAT_EXTENSIBLE sub-format
        } else if (std::memcmp(chunkId, "data", 4) == 0) {
            dataOffset = chunkData;
            dataSize = std::min<std::size_t>(chunkSize, bytes.size() - chunkData);
        }
        pos = chunkData + chunkSize + (chunkSize & 1u);
    }

    if (channels <= 0 || bits <= 0 || dataOffset == 0 || dataSize == 0) return false;
    const int bytesPerSample = bits / 8;
    if (bytesPerSample <= 0) return false;
    const std::size_t frames = dataSize / (static_cast<std::size_t>(bytesPerSample) *
                                           static_cast<std::size_t>(channels));
    out.samples.resize(frames * static_cast<std::size_t>(channels));
    out.numChannels = channels;
    out.sampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    out.numFrames = static_cast<int>(frames);

    for (std::size_t i = 0; i < out.samples.size(); ++i) {
        const std::uint8_t* p = bytes.data() + dataOffset + i * static_cast<std::size_t>(bytesPerSample);
        float value = 0.0f;
        if (format == 3 && bits == 32) {
            float f = 0.0f;
            std::memcpy(&f, p, sizeof(f));
            value = f;
        } else if (bits == 8) {
            value = (static_cast<float>(p[0]) - 128.0f) / 128.0f;
        } else if (bits == 16) {
            const auto v = static_cast<std::int16_t>(p[0] | (p[1] << 8));
            value = static_cast<float>(v) / 32768.0f;
        } else if (bits == 24) {
            std::int32_t v = p[0] | (p[1] << 8) | (p[2] << 16);
            if (v & 0x800000) v |= ~0xFFFFFF;
            value = static_cast<float>(v) / 8388608.0f;
        } else if (bits == 32) {
            std::int32_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            value = static_cast<float>(static_cast<double>(v) / 2147483648.0);
        }
        out.samples[i] = value;
    }
    return true;
}

} // namespace ss
