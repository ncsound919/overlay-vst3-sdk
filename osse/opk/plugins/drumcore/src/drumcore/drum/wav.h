// drum/wav.h - 24-bit PCM writer and PCM/float reader.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace drum {

struct WavInfo {
  int channels = 0;
  int bits = 0;
  double sample_rate = 0.0;
  std::size_t frames = 0;
};

// Interleaved float samples in [-1, 1], written as 16- or 24-bit PCM.
bool write_wav(const std::string& path, const float* interleaved, std::size_t frames,
               int channels, double sample_rate, int bits, std::string* error = nullptr);

// Mixes every channel to mono for analysis. Supports PCM 8/16/24/32 and float 32/64.
bool read_wav_mono(const std::string& path, std::vector<double>& mono, WavInfo* info,
                   std::string* error = nullptr);

// 24-bit round-trip helper used by the tests.
bool read_wav_raw(const std::string& path, std::vector<double>& interleaved, WavInfo* info,
                  std::string* error = nullptr);

}  // namespace drum
