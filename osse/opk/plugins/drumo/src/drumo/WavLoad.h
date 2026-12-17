#pragma once

// Runtime WAV loading for user one-shots. The factory bank is embedded at
// build time; user samples come from disk and are decoded on the message
// thread into mono 16-bit PCM, the same format the engine plays.

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace drumo {

struct LoadedWav {
    std::vector<std::int16_t> pcm;  // mono
    float sampleRate = 0.0f;

    bool valid() const noexcept { return !pcm.empty() && sampleRate > 0.0f; }
};

namespace wav_detail {

inline std::uint16_t readU16(const unsigned char* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

inline std::uint32_t readU32(const unsigned char* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline std::int32_t signExtend(std::uint32_t value, int bits) noexcept {
    const std::uint32_t shift = 32u - static_cast<std::uint32_t>(bits);
    return static_cast<std::int32_t>(value << shift) >> shift;
}

inline float sampleToFloat(const unsigned char* p, int bits, bool isFloat) noexcept {
    if (isFloat) {
        if (bits == 32) {
            const std::uint32_t raw = readU32(p);
            float value = 0.0f;
            std::memcpy(&value, &raw, sizeof(value));
            return value;
        }
        if (bits == 64) {
            const std::uint32_t lo = readU32(p);
            const std::uint32_t hi = readU32(p + 4);
            const std::uint64_t raw = (static_cast<std::uint64_t>(hi) << 32) | lo;
            double value = 0.0;
            std::memcpy(&value, &raw, sizeof(value));
            return static_cast<float>(value);
        }
        return 0.0f;
    }
    switch (bits) {
        case 8:  // unsigned
            return (static_cast<float>(p[0]) - 128.0f) / 128.0f;
        case 16:
            return static_cast<float>(static_cast<std::int16_t>(readU16(p))) / 32768.0f;
        case 24:
            return static_cast<float>(signExtend(readU32(p) & 0xffffffu, 24)) / 8388608.0f;
        case 32:
            return static_cast<float>(static_cast<std::int32_t>(readU32(p))) / 2147483648.0f;
        default:
            return 0.0f;
    }
}

inline std::int16_t toPcm16(float value) noexcept {
    if (!(value == value)) return 0;  // NaN
    if (value > 1.0f) value = 1.0f;
    if (value < -1.0f) value = -1.0f;
    return static_cast<std::int16_t>(value * 32767.0f);
}

}  // namespace wav_detail

// Decodes a RIFF/WAVE file (PCM 8/16/24/32-bit, IEEE float 32/64-bit,
// WAVE_FORMAT_EXTENSIBLE) and downmixes it to mono. Inputs longer than
// `maxSeconds` are rejected so a stray long file cannot balloon memory.
inline bool loadWavMono16(const std::filesystem::path& path, LoadedWav& out,
                          double maxSeconds = 5.0) {
    using namespace wav_detail;
    out = LoadedWav{};

    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)),
                                    std::istreambuf_iterator<char>());
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
        std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        return false;
    }

    int channels = 0;
    int bits = 0;
    int format = 0;  // 1 = PCM, 3 = float
    std::uint32_t sampleRate = 0;
    const unsigned char* data = nullptr;
    std::size_t dataSize = 0;

    std::size_t offset = 12;
    while (offset + 8 <= bytes.size()) {
        const unsigned char* chunk = bytes.data() + offset;
        const std::uint32_t chunkSize = readU32(chunk + 4);
        const std::size_t payload = offset + 8;
        if (payload + chunkSize > bytes.size()) break;
        if (std::memcmp(chunk, "fmt ", 4) == 0 && chunkSize >= 16) {
            format = readU16(bytes.data() + payload);
            channels = readU16(bytes.data() + payload + 2);
            sampleRate = readU32(bytes.data() + payload + 4);
            bits = readU16(bytes.data() + payload + 14);
            if (format == 0xFFFE && chunkSize >= 40) {
                // WAVE_FORMAT_EXTENSIBLE: the real format is the subformat GUID.
                format = readU16(bytes.data() + payload + 24);
            }
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            data = bytes.data() + payload;
            // A truncated/malformed chunk must not read past the file.
            dataSize = std::min<std::size_t>(chunkSize, bytes.size() - payload);
        }
        offset = payload + chunkSize + (chunkSize & 1u);  // chunks are word-aligned
    }

    if (channels <= 0 || bits <= 0 || sampleRate == 0 || data == nullptr) return false;
    if (format != 1 && format != 3) return false;
    if (format == 3 && bits != 32 && bits != 64) return false;
    if (format == 1 && bits != 8 && bits != 16 && bits != 24 && bits != 32) return false;

    const int bytesPerSample = bits / 8;
    const std::size_t frameBytes =
        static_cast<std::size_t>(bytesPerSample) * static_cast<std::size_t>(channels);
    if (frameBytes == 0) return false;
    std::size_t frames = dataSize / frameBytes;
    const auto maxFrames = static_cast<std::size_t>(maxSeconds * sampleRate);
    if (maxFrames > 0 && frames > maxFrames) frames = maxFrames;
    if (frames == 0) return false;

    out.pcm.resize(frames);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        float sum = 0.0f;
        for (int channel = 0; channel < channels; ++channel) {
            const unsigned char* p =
                data + frame * frameBytes + static_cast<std::size_t>(channel * bytesPerSample);
            sum += sampleToFloat(p, bits, format == 3);
        }
        out.pcm[frame] = toPcm16(sum / static_cast<float>(channels));
    }
    out.sampleRate = static_cast<float>(sampleRate);
    return true;
}

}  // namespace drumo
