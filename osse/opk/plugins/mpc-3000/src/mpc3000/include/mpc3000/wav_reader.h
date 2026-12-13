#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mpc3000 {

struct DecodedAudio {
  uint32_t sampleRate = 0;
  uint16_t channels = 0;
  uint64_t frames = 0;
  std::vector<float> samples; // interleaved
};

// Decodes a RIFF/WAVE file from memory. Supports PCM 8/16/24/32 and IEEE float 32.
bool decodeWav(const uint8_t* data, size_t size, DecodedAudio& out, std::string* error = nullptr);
bool decodeWavFile(const std::string& path, DecodedAudio& out, std::string* error = nullptr);

// Generic audio decode (WAV, SND/Akai MPC). Detects by magic/extension.
bool decodeAudio(const uint8_t* data, size_t size, const std::string& hintName, DecodedAudio& out, std::string* error = nullptr);
bool decodeAudioFile(const std::string& path, DecodedAudio& out, std::string* error = nullptr);

} // namespace mpc3000
