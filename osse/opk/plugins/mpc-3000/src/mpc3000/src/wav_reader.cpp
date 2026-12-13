#include "mpc3000/wav_reader.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>

namespace mpc3000 {
namespace {

inline uint16_t rd16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
inline uint32_t rd32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline bool fourcc(const uint8_t* p, const char* c) { return std::memcmp(p, c, 4) == 0; }

bool fail(std::string* error, const std::string& message) {
  if (error) *error = message;
  return false;
}

} // namespace

bool decodeWav(const uint8_t* data, size_t size, DecodedAudio& out, std::string* error) {
  out = DecodedAudio{};
  if (!data || size < 12) return fail(error, "file too small");
  if (!fourcc(data, "RIFF") || !fourcc(data + 8, "WAVE")) return fail(error, "not a RIFF/WAVE file");

  uint16_t audioFormat = 0;
  uint16_t channels = 0;
  uint32_t sampleRate = 0;
  uint16_t bitsPerSample = 0;
  const uint8_t* audio = nullptr;
  uint32_t audioBytes = 0;

  size_t pos = 12;
  while (pos + 8 <= size) {
    const uint8_t* id = data + pos;
    const uint32_t chunkSize = rd32(data + pos + 4);
    const size_t body = pos + 8;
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

  if (!audio || channels == 0 || audioBytes == 0) return fail(error, "missing fmt/data");
  if (audioFormat != 1 && audioFormat != 3) return fail(error, "unsupported WAV format");
  // A zero rate makes the playback step zero: the sample would load and then
  // never advance, so reject it here instead of failing silently later.
  if (sampleRate == 0) return fail(error, "invalid sample rate");

  // Only the shapes with a decode path are accepted. Anything else used to
  // fall through every branch and return all-zero samples as a "success".
  const bool supportedDepth = (audioFormat == 3)
      ? bitsPerSample == 32  // IEEE float is defined at 32 bits here
      : (bitsPerSample == 8 || bitsPerSample == 16 || bitsPerSample == 24 || bitsPerSample == 32);
  if (!supportedDepth) return fail(error, "unsupported bits per sample: " + std::to_string(bitsPerSample));

  const uint16_t bytesPerSample = uint16_t(bitsPerSample / 8);

  const uint64_t totalSamples = audioBytes / bytesPerSample;
  out.sampleRate = sampleRate;
  out.channels = channels;
  out.frames = totalSamples / channels;
  out.samples.resize(size_t(totalSamples));

  for (uint64_t i = 0; i < totalSamples; i++) {
    const uint8_t* p = audio + i * bytesPerSample;
    float v = 0.0f;
    if (audioFormat == 3 && bitsPerSample == 32) {
      float f = 0.0f;
      std::memcpy(&f, p, sizeof(float));
      v = f;
    } else if (bitsPerSample == 8) {
      v = (float(p[0]) - 128.0f) / 128.0f;
    } else if (bitsPerSample == 16) {
      v = float(int16_t(rd16(p))) / 32768.0f;
    } else if (bitsPerSample == 24) {
      int32_t s = int32_t(p[0]) | (int32_t(p[1]) << 8) | (int32_t(p[2]) << 16);
      if (s & 0x800000) s |= ~0xFFFFFF;
      v = float(s) / 8388608.0f;
    } else if (bitsPerSample == 32) {
      v = float(int32_t(rd32(p))) / 2147483648.0f;
    }
    out.samples[size_t(i)] = v;
  }

  return true;
}

bool decodeWavFile(const std::string& path, DecodedAudio& out, std::string* error) {
  std::ifstream file(path, std::ios::binary);
  if (!file) return fail(error, "cannot open " + path);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  return decodeWav(bytes.data(), bytes.size(), out, error);
}

static std::string lowerExt(const std::string& name) {
  auto dot = name.find_last_of('.');
  std::string ext = (dot == std::string::npos) ? std::string() : name.substr(dot);
  for (auto& c : ext) c = char(std::tolower((unsigned char)c));
  return ext;
}

static bool decodeSnd(const uint8_t* data, size_t size, DecodedAudio& out, std::string* error) {
  out = DecodedAudio{};
  if (!data || size < 16) return fail(error, "SND file too small");

  struct Cand { size_t header; uint32_t rate; uint16_t ch; uint16_t bits; uint64_t frames; int score; };
  std::vector<Cand> cands;

  auto addCand = [&](size_t h, uint32_t rate, uint16_t ch, uint16_t bits, int score) {
    if (h >= size) return;
    if (ch < 1 || ch > 2) return;
    if (!(bits == 8 || bits == 16 || bits == 24 || bits == 32)) return;
    if (rate < 4000 || rate > 192000) return;
    const size_t payload = size - h;
    const size_t bps = bits / 8;
    if (payload < bps * ch) return;
    const uint64_t frames = payload / (bps * ch);
    if (frames == 0) return;
    cands.push_back({h, rate, ch, bits, frames, score});
  };

  const bool mpcSig = (size >= 2 && data[0] == 0x01 && data[1] == 0x04);
  const bool sndTag = (size >= 4 && (fourcc(data, "SND ") || fourcc(data, ".snd") || fourcc(data, "snd ")));

  if (mpcSig) {
    // MPC2000/XL SND: 42-byte header common. Fields vary by revision.
    if (size >= 42) {
      const uint32_t rate16 = rd16(data + 38);
      const uint32_t rate32 = rd32(data + 36);
      if (rate16 >= 4000 && rate16 <= 192000) addCand(42, rate16, 1, 16, 100);
      if (rate32 >= 4000 && rate32 <= 192000) addCand(42, rate32, 1, 16, 90);
      addCand(42, 44100, 1, 16, 60);
    }
    // MPC3000/S3000 style: 96-byte header
    if (size >= 96) {
      const uint32_t r0 = rd32(data + 0x0C);
      const uint32_t r1 = rd32(data + 0x10);
      const uint32_t r2 = rd16(data + 0x0A);
      if (r0 >= 4000 && r0 <= 192000) addCand(96, r0, 1, 16, 95);
      if (r1 >= 4000 && r1 <= 192000) addCand(96, r1, 1, 16, 94);
      if (r2 >= 4000 && r2 <= 192000) addCand(96, r2, 1, 16, 93);
      addCand(96, 44100, 1, 16, 50);
    }
  }
  if (sndTag) {
    for (size_t h : {16u,24u,32u,42u,48u,56u,96u,128u,256u}) addCand(h, 44100, 1, 16, 40);
  }

  // Generic fallbacks
  addCand(42, 44100, 1, 16, 20);
  addCand(96, 44100, 1, 16, 19);
  addCand(128, 44100, 1, 16, 18);
  addCand(24, 44100, 1, 16, 10);
  if (!(size >= 12 && fourcc(data, "RIFF"))) addCand(0, 44100, 1, 16, 5);

  if (cands.empty()) return fail(error, "unsupported SND format");

  std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
    if (a.score != b.score) return a.score > b.score;
    if (a.header != b.header) return a.header > b.header;
    return a.frames < b.frames;
  });

  const Cand c = cands.front();
  out.sampleRate = c.rate;
  out.channels = c.ch;
  out.frames = c.frames;
  out.samples.resize(size_t(c.frames * c.ch));
  const uint8_t* audio = data + c.header;
  const uint64_t total = c.frames * c.ch;
  const size_t bps = c.bits / 8;
  for (uint64_t i = 0; i < total; ++i) {
    const uint8_t* p = audio + i * bps;
    float v = 0.0f;
    if (c.bits == 8) v = (float(p[0]) - 128.0f) / 128.0f;
    else if (c.bits == 16) v = float(int16_t(rd16(p))) / 32768.0f;
    else if (c.bits == 24) {
      int32_t s32 = int32_t(p[0]) | (int32_t(p[1]) << 8) | (int32_t(p[2]) << 16);
      if (s32 & 0x800000) s32 |= ~0xFFFFFF;
      v = float(s32) / 8388608.0f;
    } else if (c.bits == 32) v = float(int32_t(rd32(p))) / 2147483648.0f;
    out.samples[size_t(i)] = v;
  }
  return true;
}

bool decodeAudio(const uint8_t* data, size_t size, const std::string& hintName, DecodedAudio& out, std::string* error) {
  if (data && size >= 12 && fourcc(data, "RIFF") && fourcc(data + 8, "WAVE"))
    return decodeWav(data, size, out, error);

  const std::string ext = lowerExt(hintName);
  if (ext == ".wav") return decodeWav(data, size, out, error);
  if (ext == ".snd") return decodeSnd(data, size, out, error);

  // Try WAV, then SND
  {
    std::string wavErr;
    if (decodeWav(data, size, out, &wavErr)) return true;
    std::string sndErr;
    if (decodeSnd(data, size, out, &sndErr)) return true;
    if (error) *error = "unsupported audio format: " + wavErr;
  }
  return false;
}

bool decodeAudioFile(const std::string& path, DecodedAudio& out, std::string* error) {
  std::ifstream file(path, std::ios::binary);
  if (!file) return fail(error, "cannot open " + path);
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  const std::string name = path.substr(path.find_last_of("/\\") + 1);
  return decodeAudio(bytes.data(), bytes.size(), name, out, error);
}

} // namespace mpc3000
