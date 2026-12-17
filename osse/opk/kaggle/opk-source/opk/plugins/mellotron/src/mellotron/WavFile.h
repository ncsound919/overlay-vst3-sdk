#pragma once

// WAV decoding for the Mellotron port. Message thread only.
//
// The JUCE original decoded through juce::AudioFormatManager
// (registerBasicFormats), so it could read WAV, AIFF, FLAC and OGG. The shipped
// Mellotron sample library is 100% .wav (350 files), so this port decodes
// RIFF/WAVE only: PCM 8/16/24/32-bit, IEEE float 32/64-bit and
// WAVE_FORMAT_EXTENSIBLE. AIFF and the compressed formats are not decoded; the
// UI file action documents that.
//
// The WAV decode path is adapted from the OPK fleet decoder at
// `plugins/chord-studio-rompler/src/rompler/WavFile.h` (itself adapted from
// `plugins/chop-station/src/chop/WavFile.h`); the returned layout is trimmed to
// what the Mellotron engine consumes (interleaved float frames, max 2 channels).

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace mellotron {

struct LoadedAudio {
    std::vector<float> interleaved; // frames * channels
    int channels = 0;
    int frames = 0;
    double sampleRate = 0.0;

    bool ok() const noexcept { return channels > 0 && frames > 0; }
};

namespace wav_detail {

inline std::uint16_t le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

inline std::uint32_t le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline std::vector<std::uint8_t> readFileBytes(const std::filesystem::path& path) {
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

} // namespace wav_detail

inline LoadedAudio loadWavBytes(const std::uint8_t* bytes, std::size_t size) {
    using namespace wav_detail;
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
    constexpr std::size_t kMaxFrames = 1u << 24; // same cap as the fleet decoder
    frames = std::min(frames, kMaxFrames);
    if (frames == 0) return result;

    const int outChannels = std::min(2, channels);
    result.channels = outChannels;
    result.frames = static_cast<int>(frames);
    result.sampleRate = static_cast<double>(sampleRate);
    result.interleaved.resize(frames * static_cast<std::size_t>(outChannels));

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
            result.interleaved[frame * static_cast<std::size_t>(outChannels) +
                               static_cast<std::size_t>(channel)] =
                decode(frameStart + static_cast<std::size_t>(channel) * bytesPerSample);
        }
    }
    return result;
}

inline LoadedAudio loadWavFile(const std::filesystem::path& path) {
    const auto bytes = wav_detail::readFileBytes(path);
    if (bytes.size() < 12) return {};
    return loadWavBytes(bytes.data(), bytes.size());
}

} // namespace mellotron
