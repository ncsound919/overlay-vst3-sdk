#pragma once

// Audio file decoding for the Chord Studio Rompler port. Message thread only.
//
// WAV decoding is adapted from `plugins/chop-station/src/chop/WavFile.h` (same
// OPK fleet; itself adapted from the Overlay shared `IrLoader`): RIFF/WAVE,
// PCM 8/16/24/32, float 32/64 and WAVE_FORMAT_EXTENSIBLE. AIFF/AIFC PCM
// decoding is an own implementation. Compressed formats (FLAC/OGG/MP3) that
// the JUCE original decoded through AudioFormatManager are not decoded here;
// the UI file action documents that.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "AudioBuffer.h"

namespace romp {

struct LoadedAudio {
    AudioBuffer buffer;
    double sampleRate = 48000.0;

    bool ok() const noexcept { return buffer.getNumSamples() > 0; }
};

namespace audio_detail {

inline std::uint16_t le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

inline std::uint32_t le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline std::uint16_t be16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>((p[0] << 8) | p[1]);
}

inline std::uint32_t be32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

// 80-bit IEEE extended (AIFF sample rate field).
inline double beExtended80(const std::uint8_t* p) noexcept {
    const int sign = (p[0] & 0x80) != 0 ? -1 : 1;
    const int exponent = ((p[0] & 0x7f) << 8) | p[1];
    const std::uint64_t mantissa = (static_cast<std::uint64_t>(be32(p + 2)) << 32) |
                                  static_cast<std::uint64_t>(be32(p + 6));
    if (exponent == 0 && mantissa == 0) return 0.0;
    return sign * std::ldexp(static_cast<double>(mantissa), exponent - 16383 - 63);
}

inline std::vector<std::uint8_t> readFileBytes(const std::string& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return {};
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    stream.seekg(0, std::ios::beg);
    if (size <= 0) return {};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    stream.read(reinterpret_cast<char*>(bytes.data()), size);
    if (!stream) return {};
    return bytes;
}

} // namespace audio_detail

// Decodes RIFF/WAVE. Returns an empty buffer on any failure.
inline LoadedAudio loadWavBytes(const std::uint8_t* bytes, std::size_t size) {
    using namespace audio_detail;
    LoadedAudio result;

    if (size < 12 || std::memcmp(bytes, "RIFF", 4) != 0 || std::memcmp(bytes + 8, "WAVE", 4) != 0) {
        return result;
    }

    const std::uint8_t* fmt = nullptr;
    std::uint32_t fmtSize = 0;
    const std::uint8_t* data = nullptr;
    std::uint32_t dataSize = 0;

    std::size_t pos = 12;
    while (pos + 8 <= size) {
        const std::uint8_t* id = bytes + pos;
        const std::uint32_t chunkSize = le32(bytes + pos + 4);
        const std::size_t body = pos + 8;
        if (body + chunkSize > size) break;
        if (std::memcmp(id, "fmt ", 4) == 0) {
            fmt = bytes + body;
            fmtSize = chunkSize;
        } else if (std::memcmp(id, "data", 4) == 0) {
            data = bytes + body;
            dataSize = chunkSize;
        }
        pos = body + chunkSize + (chunkSize & 1u);
    }

    if (fmt == nullptr || fmtSize < 16 || data == nullptr || dataSize == 0) return result;

    std::uint16_t format = le16(fmt);
    const int channels = le16(fmt + 2);
    const std::uint32_t sampleRate = le32(fmt + 4);
    const int bits = le16(fmt + 14);
    if (format == 0xFFFE && fmtSize >= 40) format = le16(fmt + 24);
    if (channels < 1 || sampleRate == 0 || bits < 8) return result;

    const bool isFloat = format == 3;
    const bool isPcm = format == 1;
    if (!isFloat && !isPcm) return result;

    const int bytesPerSample = bits / 8;
    const std::size_t frameBytes =
        static_cast<std::size_t>(bytesPerSample) * static_cast<std::size_t>(channels);
    if (frameBytes == 0) return result;

    std::size_t frames = dataSize / frameBytes;
    constexpr std::size_t kMaxFrames = 1u << 24; // ~5.5 min at 48 kHz, same cap as the fleet
    frames = std::min(frames, kMaxFrames);
    if (frames == 0) return result;

    const int outChannels = std::min(2, channels);
    result.buffer.setSize(outChannels, static_cast<int>(frames));
    result.sampleRate = static_cast<double>(sampleRate);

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
                const std::int16_t value = static_cast<std::int16_t>(le16(p));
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
                const std::int32_t value = static_cast<std::int32_t>(le32(p));
                return static_cast<float>(value) / 2147483648.0f;
            }
            default:
                return 0.0f;
        }
    };

    for (std::size_t frame = 0; frame < frames; ++frame) {
        const std::uint8_t* frameStart = data + frame * frameBytes;
        for (int channel = 0; channel < outChannels; ++channel) {
            result.buffer.setSample(
                channel, static_cast<int>(frame),
                decode(frameStart + static_cast<std::size_t>(channel) * bytesPerSample));
        }
    }
    return result;
}

// Decodes AIFF / AIFC PCM (big-endian, or "sowt" little-endian). Returns an
// empty buffer on any failure.
inline LoadedAudio loadAiffBytes(const std::uint8_t* bytes, std::size_t size) {
    using namespace audio_detail;
    LoadedAudio result;

    if (size < 12 || std::memcmp(bytes, "FORM", 4) != 0 ||
        (std::memcmp(bytes + 8, "AIFF", 4) != 0 && std::memcmp(bytes + 8, "AIFC", 4) != 0)) {
        return result;
    }

    const std::uint8_t* comm = nullptr;
    std::uint32_t commSize = 0;
    const std::uint8_t* ssnd = nullptr;
    std::uint32_t ssndSize = 0;

    std::size_t pos = 12;
    while (pos + 8 <= size) {
        const std::uint32_t chunkSize = be32(bytes + pos + 4);
        const std::size_t body = pos + 8;
        if (body + chunkSize > size) break;
        if (std::memcmp(bytes + pos, "COMM", 4) == 0) {
            comm = bytes + body;
            commSize = chunkSize;
        } else if (std::memcmp(bytes + pos, "SSND", 4) == 0) {
            ssnd = bytes + body;
            ssndSize = chunkSize;
        }
        pos = body + chunkSize + (chunkSize & 1u);
    }

    if (comm == nullptr || commSize < 18 || ssnd == nullptr || ssndSize < 8) return result;

    const int channels = be16(comm);
    const std::uint32_t declaredFrames = be32(comm + 2);
    const int bits = be16(comm + 6);
    const double sampleRate = beExtended80(comm + 8);
    bool littleEndian = false;
    if (commSize >= 22) {
        // AIFC compression type: "sowt" is little-endian PCM, "NONE"/"twos"
        // are big-endian. Anything else (compressed) is unsupported.
        const char* type = reinterpret_cast<const char*>(comm + 18);
        if (std::memcmp(type, "sowt", 4) == 0) littleEndian = true;
        else if (std::memcmp(type, "NONE", 4) != 0 && std::memcmp(type, "twos", 4) != 0) return result;
    }

    if (channels < 1 || sampleRate < 1.0 || bits < 8 || (bits % 8) != 0) return result;

    const std::uint32_t offset = be32(ssnd);
    const std::uint32_t blockSize = be32(ssnd + 4);
    (void)blockSize;
    const std::size_t dataBytes = ssndSize - 8;
    const std::size_t frameBytes =
        static_cast<std::size_t>(bits / 8) * static_cast<std::size_t>(channels);
    if (frameBytes == 0 || offset > dataBytes) return result;

    std::size_t frames = (dataBytes - offset) / frameBytes;
    frames = std::min<std::size_t>(frames, declaredFrames > 0 ? declaredFrames : frames);
    constexpr std::size_t kMaxFrames = 1u << 24;
    frames = std::min(frames, kMaxFrames);
    if (frames == 0) return result;

    const int outChannels = std::min(2, channels);
    result.buffer.setSize(outChannels, static_cast<int>(frames));
    result.sampleRate = sampleRate;

    const std::uint8_t* data = ssnd + 8 + offset;
    auto valueAt = [&](const std::uint8_t* p, int byteCount) -> std::int32_t {
        std::uint32_t value = 0;
        if (littleEndian) {
            for (int i = byteCount - 1; i >= 0; --i) value = (value << 8) | p[i];
        } else {
            for (int i = 0; i < byteCount; ++i) value = (value << 8) | p[i];
        }
        // Sign-extend.
        const int shift = 32 - byteCount * 8;
        return static_cast<std::int32_t>(value << shift) >> shift;
    };

    const int bytesPerSample = bits / 8;
    const float scale = 1.0f / static_cast<float>(std::int64_t(1) << (bits - 1));

    for (std::size_t frame = 0; frame < frames; ++frame) {
        const std::uint8_t* frameStart = data + frame * frameBytes;
        for (int channel = 0; channel < outChannels; ++channel) {
            const std::int32_t raw =
                valueAt(frameStart + static_cast<std::size_t>(channel) * bytesPerSample,
                        bytesPerSample);
            result.buffer.setSample(channel, static_cast<int>(frame),
                                    static_cast<float>(raw) * scale);
        }
    }
    return result;
}

// Decodes a supported audio file by content sniffing (WAV, AIFF/AIFC).
inline LoadedAudio loadAudioFile(const std::string& path) {
    const auto bytes = audio_detail::readFileBytes(path);
    if (bytes.size() < 12) return {};
    if (std::memcmp(bytes.data(), "RIFF", 4) == 0) return loadWavBytes(bytes.data(), bytes.size());
    if (std::memcmp(bytes.data(), "FORM", 4) == 0) return loadAiffBytes(bytes.data(), bytes.size());
    return {};
}

} // namespace romp
