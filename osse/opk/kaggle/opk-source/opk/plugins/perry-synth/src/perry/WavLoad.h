#pragma once

// Minimal RIFF/WAVE reader for the sample slots (one-shot and crackle).
// Message thread only. Supports PCM 8/16/24/32-bit integer and 32/64-bit
// float, any channel count (downmixed to mono). Not a general audio-file
// decoder: formats the original loaded through JUCE (AIFF/FLAC/MP3) are
// rejected with a clear error instead of being mis-decoded.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace perry {

inline std::uint32_t readLe32(const unsigned char* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline std::uint16_t readLe16(const unsigned char* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

// Decodes `path` into mono float samples. `maxFrames` bounds the decoded data
// (embedded session data is untrusted). Returns false and fills `error`.
inline bool loadWavMono(const std::string& path, std::vector<float>& out, double& sampleRate,
                        std::string& error, std::size_t maxFrames = 16u * 1024u * 1024u) {
    out.clear();
    sampleRate = 0.0;
#ifdef _MSC_VER
    std::FILE* file = nullptr;
    if (fopen_s(&file, path.c_str(), "rb") != 0) file = nullptr;
#else
    std::FILE* file = std::fopen(path.c_str(), "rb");
#endif
    if (file == nullptr) {
        error = "File not found or unreadable.";
        return false;
    }

    unsigned char header[12] = {};
    if (std::fread(header, 1, 12, file) != 12 ||
        std::memcmp(header, "RIFF", 4) != 0 || std::memcmp(header + 8, "WAVE", 4) != 0) {
        std::fclose(file);
        error = "Not a RIFF/WAVE file (only WAV is supported by this port).";
        return false;
    }

    std::uint16_t channels = 0;
    std::uint16_t bits = 0;
    std::uint16_t format = 0;
    std::uint32_t rate = 0;
    std::vector<unsigned char> data;
    bool haveFormat = false;

    for (;;) {
        unsigned char chunk[8] = {};
        if (std::fread(chunk, 1, 8, file) != 8) break;
        const std::uint32_t size = readLe32(chunk + 4);
        if (std::memcmp(chunk, "fmt ", 4) == 0) {
            if (size < 16) break;
            std::vector<unsigned char> fmt(size);
            if (std::fread(fmt.data(), 1, size, file) != size) break;
            format = readLe16(fmt.data());
            channels = readLe16(fmt.data() + 2);
            rate = readLe32(fmt.data() + 4);
            bits = readLe16(fmt.data() + 14);
            if (format == 0xFFFE && size >= 40) format = readLe16(fmt.data() + 24);
            haveFormat = true;
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            if (size > 64u * 1024u * 1024u) {
                std::fclose(file);
                error = "Audio data too long.";
                return false;
            }
            data.resize(size);
            if (std::fread(data.data(), 1, size, file) != size) {
                std::fclose(file);
                error = "Truncated audio data.";
                return false;
            }
        } else if (std::fseek(file, static_cast<long>(size), SEEK_CUR) != 0) {
            break;
        }
        if ((size & 1u) != 0u) std::fseek(file, 1, SEEK_CUR);
    }
    std::fclose(file);

    if (!haveFormat || channels == 0 || rate == 0 || data.empty()) {
        error = "WAV is missing a format or data chunk.";
        return false;
    }
    const bool isFloat = (format == 3);
    const bool isPcm = (format == 1);
    if (!isFloat && !isPcm) {
        error = "Unsupported WAV encoding.";
        return false;
    }
    if (isPcm && bits != 8 && bits != 16 && bits != 24 && bits != 32) {
        error = "Unsupported PCM bit depth.";
        return false;
    }
    if (isFloat && bits != 32 && bits != 64) {
        error = "Unsupported float bit depth.";
        return false;
    }

    const std::size_t bytesPerSample = bits / 8u;
    const std::size_t frameBytes = bytesPerSample * channels;
    if (frameBytes == 0) {
        error = "Invalid frame size.";
        return false;
    }
    const std::size_t frames = data.size() / frameBytes;
    if (frames == 0) {
        error = "WAV contains no audio frames.";
        return false;
    }
    if (frames > maxFrames) {
        error = "WAV is too long.";
        return false;
    }

    out.resize(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        float sum = 0.0f;
        for (std::uint16_t c = 0; c < channels; ++c) {
            const unsigned char* p = data.data() + i * frameBytes + c * bytesPerSample;
            float v = 0.0f;
            if (isFloat && bits == 32) {
                std::uint32_t raw = readLe32(p);
                std::memcpy(&v, &raw, sizeof(v));
            } else if (isFloat && bits == 64) {
                std::uint64_t raw = static_cast<std::uint64_t>(readLe32(p)) |
                                    (static_cast<std::uint64_t>(readLe32(p + 4)) << 32);
                double d = 0.0;
                std::memcpy(&d, &raw, sizeof(d));
                v = static_cast<float>(d);
            } else if (bits == 8) {
                v = (static_cast<float>(p[0]) - 128.0f) / 128.0f;
            } else if (bits == 16) {
                v = static_cast<float>(static_cast<std::int16_t>(readLe16(p))) / 32768.0f;
            } else if (bits == 24) {
                std::int32_t s = static_cast<std::int32_t>(
                    (static_cast<std::uint32_t>(p[0]) << 8) |
                    (static_cast<std::uint32_t>(p[1]) << 16) |
                    (static_cast<std::uint32_t>(p[2]) << 24));
                v = static_cast<float>(s >> 8) / 8388608.0f;
            } else {
                std::int32_t s = static_cast<std::int32_t>(readLe32(p));
                v = static_cast<float>(s) / 2147483648.0f;
            }
            sum += v;
        }
        out[i] = sum / static_cast<float>(channels);
    }
    sampleRate = static_cast<double>(rate);
    return true;
}

} // namespace perry
