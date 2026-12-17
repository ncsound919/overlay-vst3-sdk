#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace selfsynth::test_support {

struct MonoAudio {
    int sample_rate{0};
    std::vector<float> samples;
};

namespace detail {

inline void write_u16(std::ofstream &out, std::uint16_t value) {
    const char bytes[2]{static_cast<char>(value & 0xFF), static_cast<char>((value >> 8U) & 0xFF)};
    out.write(bytes, 2);
}

inline void write_u32(std::ofstream &out, std::uint32_t value) {
    const char bytes[4]{static_cast<char>(value & 0xFF), static_cast<char>((value >> 8U) & 0xFF),
                        static_cast<char>((value >> 16U) & 0xFF),
                        static_cast<char>((value >> 24U) & 0xFF)};
    out.write(bytes, 4);
}

inline auto read_u16(std::ifstream &in) -> std::uint16_t {
    unsigned char bytes[2]{};
    in.read(reinterpret_cast<char *>(bytes), 2);
    return static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8U));
}

inline auto read_u32(std::ifstream &in) -> std::uint32_t {
    unsigned char bytes[4]{};
    in.read(reinterpret_cast<char *>(bytes), 4);
    return static_cast<std::uint32_t>(bytes[0] | (bytes[1] << 8U) | (bytes[2] << 16U) |
                                      (bytes[3] << 24U));
}

} // namespace detail

inline void write_wav_mono(const std::filesystem::path &path, int sample_rate,
                           std::span<const float> samples) {
    std::ofstream out{path, std::ios::binary};
    if (!out) {
        throw std::runtime_error{"unable to write " + path.string()};
    }

    const auto data_size = static_cast<std::uint32_t>(samples.size() * 2);
    out.write("RIFF", 4);
    detail::write_u32(out, 36 + data_size);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    detail::write_u32(out, 16);
    detail::write_u16(out, 1);
    detail::write_u16(out, 1);
    detail::write_u32(out, static_cast<std::uint32_t>(sample_rate));
    detail::write_u32(out, static_cast<std::uint32_t>(sample_rate * 2));
    detail::write_u16(out, 2);
    detail::write_u16(out, 16);
    out.write("data", 4);
    detail::write_u32(out, data_size);

    for (const auto sample : samples) {
        const auto clamped = sample > 1.0F ? 1.0F : (sample < -1.0F ? -1.0F : sample);
        const auto quantised = static_cast<std::int16_t>(clamped * 32767.0F);
        detail::write_u16(out, static_cast<std::uint16_t>(quantised));
    }
}

inline auto read_wav_mono(const std::filesystem::path &path) -> MonoAudio {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        throw std::runtime_error{"unable to read " + path.string()};
    }

    char riff[4]{};
    char wave[4]{};
    in.read(riff, 4);
    (void)detail::read_u32(in);
    in.read(wave, 4);
    if (std::string{riff, 4} != "RIFF" || std::string{wave, 4} != "WAVE") {
        throw std::runtime_error{"not a WAV file: " + path.string()};
    }

    int sample_rate = 0;
    std::vector<float> samples;

    while (in) {
        char chunk_id[4]{};
        in.read(chunk_id, 4);
        if (!in) {
            break;
        }
        const auto chunk_size = detail::read_u32(in);
        const std::string id{chunk_id, 4};

        if (id == "fmt ") {
            const auto format = detail::read_u16(in);
            const auto channels = detail::read_u16(in);
            sample_rate = static_cast<int>(detail::read_u32(in));
            (void)detail::read_u32(in);
            (void)detail::read_u16(in);
            const auto bits = detail::read_u16(in);
            if (format != 1 || channels != 1 || bits != 16) {
                throw std::runtime_error{"only 16-bit mono PCM is supported"};
            }
            if (chunk_size > 16) {
                in.seekg(static_cast<std::streamoff>(chunk_size - 16), std::ios::cur);
            }
        } else if (id == "data") {
            samples.reserve(chunk_size / 2);
            for (std::uint32_t index = 0; index < chunk_size / 2; ++index) {
                const auto raw = detail::read_u16(in);
                samples.push_back(static_cast<float>(static_cast<std::int16_t>(raw)) / 32767.0F);
            }
        } else {
            in.seekg(static_cast<std::streamoff>(chunk_size), std::ios::cur);
        }
    }

    if (sample_rate <= 0 || samples.empty()) {
        throw std::runtime_error{"empty or malformed WAV: " + path.string()};
    }
    return MonoAudio{sample_rate, std::move(samples)};
}

/// Goertzel power at one frequency, used for tolerance-based spectral checks.
inline auto goertzel_power(std::span<const float> samples, double frequency,
                           double sample_rate) -> double {
    const auto coefficient = 2.0 * std::cos(2.0 * 3.14159265358979323846 * frequency / sample_rate);
    double s0 = 0.0;
    double s1 = 0.0;
    double s2 = 0.0;
    for (const auto sample : samples) {
        s0 = static_cast<double>(sample) + coefficient * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return s1 * s1 + s2 * s2 - coefficient * s1 * s2;
}

} // namespace selfsynth::test_support
