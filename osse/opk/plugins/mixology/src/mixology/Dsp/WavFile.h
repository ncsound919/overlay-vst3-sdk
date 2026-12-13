#pragma once

// RIFF/WAVE decoding for the reference A/B player. Message thread only.
// Adapted from `plugins/chop-station/src/chop/WavFile.h` (same OPK fleet),
// which in turn adapted `plugins/overlay-reverb/src/dsp/IrLoader.h`:
// PCM 8/16/24/32, float 32/64 and WAVE_FORMAT_EXTENSIBLE. The samples are kept
// at the file's own rate; the reference player interpolates to the host rate.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace mixology
{
    struct LoadedWav
    {
        std::vector<float> left;
        std::vector<float> right;
        double sampleRate = 48000.0;

        int frames() const noexcept { return static_cast<int> (left.size()); }
        bool ok() const noexcept { return ! left.empty(); }
    };

    namespace wav_detail
    {
        inline std::uint16_t le16 (const std::uint8_t* p) noexcept
        {
            return static_cast<std::uint16_t> (p[0] | (p[1] << 8));
        }

        inline std::uint32_t le32 (const std::uint8_t* p) noexcept
        {
            return static_cast<std::uint32_t> (p[0]) | (static_cast<std::uint32_t> (p[1]) << 8) |
                   (static_cast<std::uint32_t> (p[2]) << 16) | (static_cast<std::uint32_t> (p[3]) << 24);
        }
    } // namespace wav_detail

    // Decodes a RIFF/WAVE file. Returns an empty result on any failure.
    // `maxFrames` bounds memory: a longer file is truncated, never rejected.
    inline LoadedWav loadWav (const std::string& path, int maxFrames)
    {
        LoadedWav result;

        std::ifstream stream (path, std::ios::binary);
        if (! stream)
            return result;

        std::vector<std::uint8_t> fmt;
        std::vector<std::uint8_t> data;

        char header[12] = {};
        stream.read (header, 12);
        if (! stream || std::memcmp (header, "RIFF", 4) != 0 || std::memcmp (header + 8, "WAVE", 4) != 0)
            return result;

        while (stream)
        {
            char id[4] = {};
            std::uint8_t sizeBytes[4] = {};
            stream.read (id, 4);
            stream.read (reinterpret_cast<char*> (sizeBytes), 4);
            if (! stream)
                break;

            const std::uint32_t size = wav_detail::le32 (sizeBytes);

            if (std::memcmp (id, "fmt ", 4) == 0)
            {
                fmt.resize (size);
                stream.read (reinterpret_cast<char*> (fmt.data()), size);
            }
            else if (std::memcmp (id, "data", 4) == 0)
            {
                data.resize (size);
                stream.read (reinterpret_cast<char*> (data.data()), size);
            }
            else
            {
                stream.seekg (size, std::ios::cur);
            }

            if ((size & 1u) != 0)
                stream.seekg (1, std::ios::cur);
        }

        if (fmt.size() < 16 || data.empty())
            return result;

        std::uint16_t format = wav_detail::le16 (fmt.data());
        const int channels = wav_detail::le16 (fmt.data() + 2);
        const std::uint32_t sampleRate = wav_detail::le32 (fmt.data() + 4);
        const int bits = wav_detail::le16 (fmt.data() + 14);

        if (format == 0xFFFE && fmt.size() >= 40)
            format = wav_detail::le16 (fmt.data() + 24);

        if (channels < 1 || sampleRate == 0 || bits < 8)
            return result;

        const bool isFloat = format == 3;
        const bool isPcm = format == 1;
        if (! isFloat && ! isPcm)
            return result;

        const int bytesPerSample = bits / 8;
        const std::size_t frameBytes =
            static_cast<std::size_t> (bytesPerSample) * static_cast<std::size_t> (channels);
        if (frameBytes == 0)
            return result;

        std::size_t frames = data.size() / frameBytes;
        if (maxFrames > 0)
            frames = std::min (frames, static_cast<std::size_t> (maxFrames));
        if (frames == 0)
            return result;

        result.left.assign (frames, 0.0f);
        result.right.assign (frames, 0.0f);
        result.sampleRate = static_cast<double> (sampleRate);

        const std::uint8_t* cursor = data.data();

        auto decode = [&] (const std::uint8_t* p) -> float
        {
            if (isFloat)
            {
                if (bits == 32)
                {
                    float value = 0.0f;
                    std::memcpy (&value, p, sizeof(value));
                    return value;
                }
                if (bits == 64)
                {
                    double value = 0.0;
                    std::memcpy (&value, p, sizeof(value));
                    return static_cast<float> (value);
                }
                return 0.0f;
            }
            switch (bits)
            {
                case 8:
                    return (static_cast<float> (p[0]) - 128.0f) / 128.0f;
                case 16:
                {
                    const std::int16_t value = static_cast<std::int16_t> (wav_detail::le16 (p));
                    return static_cast<float> (value) / 32768.0f;
                }
                case 24:
                {
                    std::int32_t value = static_cast<std::int32_t> (p[0]) |
                                         (static_cast<std::int32_t> (p[1]) << 8) |
                                         (static_cast<std::int32_t> (p[2]) << 16);
                    if ((value & 0x800000) != 0)
                        value |= ~0xFFFFFF;
                    return static_cast<float> (value) / 8388608.0f;
                }
                case 32:
                {
                    const std::int32_t value = static_cast<std::int32_t> (wav_detail::le32 (p));
                    return static_cast<float> (value) / 2147483648.0f;
                }
                default:
                    return 0.0f;
            }
        };

        const int sourceChannels = channels;
        for (std::size_t frame = 0; frame < frames; ++frame)
        {
            const std::uint8_t* frameStart = cursor + frame * frameBytes;
            result.left[frame] = decode (frameStart);
            result.right[frame] = sourceChannels > 1
                                      ? decode (frameStart + static_cast<std::size_t> (bytesPerSample))
                                      : result.left[frame];
        }

        return result;
    }
} // namespace mixology
