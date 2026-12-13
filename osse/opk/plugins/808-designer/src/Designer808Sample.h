#pragma once

// Sample layer support for 808 Designer.
//
// The original loaded samples through juce::AudioFormatManager (wav/aif/aiff/
// flac/ogg) into a shared juce::AudioBuffer. OPK has no audio-format codec, so:
//  - the RIFF/WAVE decoder below is adopted from the fleet's JUCE-free
//    `plugins/mpc-3000/src/mpc3000/src/wav_reader.cpp` (WAV only; AIFF, FLAC
//    and OGG are not decoded - see specs/808-designer.md);
//  - the sample lives in a fixed-capacity double buffer: the message thread
//    fills the inactive half and flips an atomic index, the audio thread pins
//    the active half for one block. No allocation, lock or free on the audio
//    thread.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "Designer808Dsp.h"

namespace designer808 {

struct DecodedAudio {
    std::uint32_t sampleRate = 0;
    std::uint16_t channels = 0;
    std::uint64_t frames = 0;
    std::vector<float> samples; // interleaved
};

namespace wavdetail {
inline std::uint16_t rd16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}
inline std::uint32_t rd32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}
inline bool fourcc(const std::uint8_t* p, const char* c) { return std::memcmp(p, c, 4) == 0; }
inline bool fail(std::string* error, const std::string& message) {
    if (error != nullptr) *error = message;
    return false;
}
} // namespace wavdetail

// Decodes a RIFF/WAVE file from memory: PCM 8/16/24/32 and IEEE float 32,
// WAVE_FORMAT_EXTENSIBLE included. Same code path as the fleet reader.
inline bool decodeWav(const std::uint8_t* data, std::size_t size, DecodedAudio& out,
                      std::string* error = nullptr) {
    using namespace wavdetail;
    out = DecodedAudio{};
    if (data == nullptr || size < 12) return fail(error, "file too small");
    if (!fourcc(data, "RIFF") || !fourcc(data + 8, "WAVE"))
        return fail(error, "not a RIFF/WAVE file");

    std::uint16_t audioFormat = 0;
    std::uint16_t channels = 0;
    std::uint32_t sampleRate = 0;
    std::uint16_t bitsPerSample = 0;
    const std::uint8_t* audio = nullptr;
    std::uint32_t audioBytes = 0;

    std::size_t pos = 12;
    while (pos + 8 <= size) {
        const std::uint8_t* id = data + pos;
        const std::uint32_t chunkSize = rd32(data + pos + 4);
        const std::size_t body = pos + 8;
        if (body + chunkSize > size) break;

        if (fourcc(id, "fmt ")) {
            if (chunkSize < 16) return fail(error, "fmt chunk too small");
            audioFormat = rd16(data + body);
            channels = rd16(data + body + 2);
            sampleRate = rd32(data + body + 4);
            bitsPerSample = rd16(data + body + 14);
            if (audioFormat == 0xFFFE && chunkSize >= 40) {
                // WAVE_FORMAT_EXTENSIBLE: actual format in the GUID's first two bytes.
                audioFormat = rd16(data + body + 24);
            }
        } else if (fourcc(id, "data")) {
            audio = data + body;
            audioBytes = chunkSize;
        }

        pos = body + chunkSize + (chunkSize & 1);
    }

    if (audio == nullptr || channels == 0 || audioBytes == 0)
        return fail(error, "missing fmt/data");
    if (audioFormat != 1 && audioFormat != 3) return fail(error, "unsupported WAV format");
    if (sampleRate == 0) return fail(error, "invalid sample rate");

    const bool supportedDepth =
        (audioFormat == 3) ? bitsPerSample == 32
                           : (bitsPerSample == 8 || bitsPerSample == 16 || bitsPerSample == 24 ||
                              bitsPerSample == 32);
    if (!supportedDepth) return fail(error, "unsupported bits per sample");

    const std::uint16_t bytesPerSample = static_cast<std::uint16_t>(bitsPerSample / 8);
    const std::uint64_t totalSamples = audioBytes / bytesPerSample;
    out.sampleRate = sampleRate;
    out.channels = channels;
    out.frames = totalSamples / channels;
    out.samples.resize(static_cast<std::size_t>(totalSamples));

    for (std::uint64_t i = 0; i < totalSamples; i++) {
        const std::uint8_t* p = audio + i * bytesPerSample;
        float v = 0.0f;
        if (audioFormat == 3 && bitsPerSample == 32) {
            float f = 0.0f;
            std::memcpy(&f, p, sizeof(float));
            v = f;
        } else if (bitsPerSample == 8) {
            v = (static_cast<float>(p[0]) - 128.0f) / 128.0f;
        } else if (bitsPerSample == 16) {
            v = static_cast<float>(static_cast<std::int16_t>(rd16(p))) / 32768.0f;
        } else if (bitsPerSample == 24) {
            std::int32_t s = static_cast<std::int32_t>(p[0]) |
                             (static_cast<std::int32_t>(p[1]) << 8) |
                             (static_cast<std::int32_t>(p[2]) << 16);
            if ((s & 0x800000) != 0) s |= ~0xFFFFFF;
            v = static_cast<float>(s) / 8388608.0f;
        } else if (bitsPerSample == 32) {
            v = static_cast<float>(static_cast<std::int32_t>(rd32(p))) / 2147483648.0f;
        }
        out.samples[static_cast<std::size_t>(i)] = v;
    }

    return true;
}

inline bool decodeWavFile(const std::string& path, DecodedAudio& out,
                          std::string* error = nullptr) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (error != nullptr) *error = "cannot open " + path;
        return false;
    }
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)),
                                         std::istreambuf_iterator<char>());
    return decodeWav(bytes.data(), bytes.size(), out, error);
}

// Fixed-capacity sample storage shared between the message thread (load) and
// the audio thread (one block at a time). Two halves; the writer only touches
// the inactive half and waits (bounded, on the message thread) while the audio
// thread is still using it.
class SampleSlot {
  public:
    // 2M frames per half: ~45 s at 44.1 kHz. Longer samples are truncated.
    static constexpr int kMaxFrames = 2 * 1024 * 1024;

    SampleSlot() {
        for (auto& half : halves_) half.resize(kMaxFrames);
    }

    // ------------------------------------------------------ message thread
    bool loadFile(const std::string& path, std::string& error) {
        DecodedAudio decoded;
        if (!decodeWavFile(path, decoded, &error)) return false;
        if (!publish(decoded, error)) return false;
        path_ = path;
        const auto slash = path.find_last_of("/\\");
        name_ = (slash == std::string::npos ? path : path.substr(slash + 1));
        const auto dot = name_.find_last_of('.');
        if (dot != std::string::npos) name_.erase(dot);
        return true;
    }

    bool loadMemory(const std::uint8_t* data, std::size_t size, std::string name,
                    std::string& error) {
        DecodedAudio decoded;
        if (!decodeWav(data, size, decoded, &error)) return false;
        if (!publish(decoded, error)) return false;
        name_ = std::move(name);
        path_.clear();
        return true;
    }

    void clear() {
        std::string error;
        DecodedAudio empty;
        (void)publish(empty, error);
        path_.clear();
        name_.clear();
    }

    bool hasSample() const noexcept { return frames_.load(std::memory_order_acquire) > 0; }
    const std::string& path() const noexcept { return path_; }
    const std::string& name() const noexcept { return name_; }

    // -------------------------------------------------------- audio thread
    // Pins the active half for the duration of one process() call.
    const SampleView* beginBlock() noexcept {
        const int index = active_.load(std::memory_order_acquire);
        const int frames = counts_[static_cast<std::size_t>(index)];
        if (frames <= 1) return nullptr;
        inUse_.store(index, std::memory_order_release);
        view_.mono = halves_[static_cast<std::size_t>(index)].data();
        view_.frames = frames;
        view_.sourceRate = rates_[static_cast<std::size_t>(index)];
        return &view_;
    }

    void endBlock() noexcept { inUse_.store(-1, std::memory_order_release); }

  private:
    bool publish(const DecodedAudio& decoded, std::string& error) {
        const int keep = active_.load(std::memory_order_acquire);
        const int target = 1 - keep;
        // The audio thread pins a half for at most one block. Spin briefly,
        // then give up rather than block forever.
        int spins = 0;
        while (inUse_.load(std::memory_order_acquire) == target) {
            if (++spins > 20000) {
                error = "sample slot busy";
                return false;
            }
            std::this_thread::yield();
        }

        std::vector<float>& half = halves_[static_cast<std::size_t>(target)];
        int frames = 0;
        double rate = 44100.0;
        if (decoded.channels > 0 && decoded.frames > 0) {
            const std::uint64_t count =
                std::min<std::uint64_t>(decoded.frames, static_cast<std::uint64_t>(kMaxFrames));
            const int channels = decoded.channels;
            for (std::uint64_t i = 0; i < count; ++i) {
                // Same mono fold as the original's at(): channel 0 when mono,
                // otherwise the average of the first two channels.
                const float* frame = decoded.samples.data() + i * channels;
                half[static_cast<std::size_t>(i)] =
                    channels <= 1 ? frame[0] : 0.5f * (frame[0] + frame[1]);
            }
            frames = static_cast<int>(count);
            rate = decoded.sampleRate > 0 ? static_cast<double>(decoded.sampleRate) : 44100.0;
        }
        counts_[static_cast<std::size_t>(target)] = frames;
        rates_[static_cast<std::size_t>(target)] = rate;
        frames_.store(frames, std::memory_order_release);
        active_.store(target, std::memory_order_release);
        return true;
    }

    std::array<std::vector<float>, 2> halves_;
    std::array<int, 2> counts_ { 0, 0 };
    std::array<double, 2> rates_ { 44100.0, 44100.0 };
    std::atomic<int> active_ { 0 };
    std::atomic<int> inUse_ { -1 };
    std::atomic<int> frames_ { 0 };
    SampleView view_ {};
    std::string path_;
    std::string name_;
};

} // namespace designer808
