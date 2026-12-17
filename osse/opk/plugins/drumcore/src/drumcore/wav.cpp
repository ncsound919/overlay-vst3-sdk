#include "drum/wav.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace drum {
namespace {

void put16(std::vector<uint8_t>& b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v & 0xff));
  b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
}

void put32(std::vector<uint8_t>& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v & 0xff));
  b.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
  b.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
  b.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
}

uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

uint32_t get32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool fail(std::string* error, const std::string& message) {
  if (error) *error = message;
  return false;
}

}  // namespace

bool write_wav(const std::string& path, const float* interleaved, std::size_t frames, int channels,
               double sample_rate, int bits, std::string* error) {
  if (!interleaved) return fail(error, "write_wav: null samples");
  if (channels < 1 || channels > 8) return fail(error, "write_wav: bad channel count");
  if (bits != 16 && bits != 24) return fail(error, "write_wav: bits must be 16 or 24");
  if (!(sample_rate >= 8000.0 && sample_rate <= 768000.0)) {
    return fail(error, "write_wav: bad sample rate");
  }

  const std::size_t bytesPerSample = static_cast<std::size_t>(bits / 8);
  const std::size_t bytesPerFrame = static_cast<std::size_t>(channels) * bytesPerSample;
  if (frames > 0x7ffffff0ULL / bytesPerFrame) return fail(error, "write_wav: too long for RIFF");
  const std::size_t dataBytes = frames * bytesPerFrame;

  std::vector<uint8_t> header;
  header.reserve(44);
  header.insert(header.end(), {'R', 'I', 'F', 'F'});
  put32(header, static_cast<uint32_t>(36 + dataBytes));
  header.insert(header.end(), {'W', 'A', 'V', 'E'});
  header.insert(header.end(), {'f', 'm', 't', ' '});
  put32(header, 16);
  put16(header, 1);  // PCM
  put16(header, static_cast<uint16_t>(channels));
  put32(header, static_cast<uint32_t>(sample_rate + 0.5));
  const uint32_t byteRate =
      static_cast<uint32_t>(sample_rate + 0.5) * static_cast<uint32_t>(channels) *
      static_cast<uint32_t>(bytesPerSample);
  put32(header, byteRate);
  put16(header, static_cast<uint16_t>(channels * static_cast<int>(bytesPerSample)));
  put16(header, static_cast<uint16_t>(bits));
  header.insert(header.end(), {'d', 'a', 't', 'a'});
  put32(header, static_cast<uint32_t>(dataBytes));

  std::vector<uint8_t> data;
  data.reserve(dataBytes);
  const std::size_t count = frames * static_cast<std::size_t>(channels);
  if (bits == 24) {
    for (std::size_t i = 0; i < count; ++i) {
      const double raw = static_cast<double>(interleaved[i]);
      if (!std::isfinite(raw)) return fail(error, "write_wav: non-finite sample");
      const double v = raw < -1.0 ? -1.0 : (raw > 1.0 ? 1.0 : raw);
      const int32_t q = static_cast<int32_t>(std::llround(v * 8388607.0));
      data.push_back(static_cast<uint8_t>(q & 0xff));
      data.push_back(static_cast<uint8_t>((q >> 8) & 0xff));
      data.push_back(static_cast<uint8_t>((q >> 16) & 0xff));
    }
  } else {
    for (std::size_t i = 0; i < count; ++i) {
      const double raw = static_cast<double>(interleaved[i]);
      if (!std::isfinite(raw)) return fail(error, "write_wav: non-finite sample");
      const double v = raw < -1.0 ? -1.0 : (raw > 1.0 ? 1.0 : raw);
      const int16_t q = static_cast<int16_t>(std::llround(v * 32767.0));
      put16(data, static_cast<uint16_t>(q));
    }
  }

  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return fail(error, "write_wav: cannot open " + path);
  bool ok = std::fwrite(header.data(), 1, header.size(), f) == header.size();
  ok = ok && std::fwrite(data.data(), 1, data.size(), f) == data.size();
  const bool closed = std::fclose(f) == 0;
  if (!ok || !closed) return fail(error, "write_wav: write failed for " + path);
  return true;
}

bool read_wav_raw(const std::string& path, std::vector<double>& interleaved, WavInfo* info,
                  std::string* error) {
  interleaved.clear();
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return fail(error, "read_wav: cannot open " + path);
  std::fseek(f, 0, SEEK_END);
  const long length = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (length < 44) {
    std::fclose(f);
    return fail(error, "read_wav: too short");
  }
  std::vector<uint8_t> bytes(static_cast<std::size_t>(length));
  const std::size_t read = std::fread(bytes.data(), 1, bytes.size(), f);
  std::fclose(f);
  if (read != bytes.size()) return fail(error, "read_wav: short read");
  if (std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
    return fail(error, "read_wav: not a RIFF/WAVE file");
  }

  int format = 0;
  int channels = 0;
  int bits = 0;
  uint32_t rate = 0;
  const uint8_t* data = nullptr;
  std::size_t dataBytes = 0;

  std::size_t pos = 12;
  while (pos + 8 <= bytes.size()) {
    const uint8_t* chunk = bytes.data() + pos;
    const uint32_t size = get32(chunk + 4);
    const std::size_t body = pos + 8;
    if (body + size > bytes.size()) break;
    if (std::memcmp(chunk, "fmt ", 4) == 0 && size >= 16) {
      format = get16(bytes.data() + body);
      channels = get16(bytes.data() + body + 2);
      rate = get32(bytes.data() + body + 4);
      bits = get16(bytes.data() + body + 14);
      if (format == 0xfffe && size >= 40) {
        format = get16(bytes.data() + body + 24);
      }
    } else if (std::memcmp(chunk, "data", 4) == 0) {
      data = bytes.data() + body;
      dataBytes = size;
    }
    pos = body + size + (size & 1u);
  }

  if (!data || channels < 1 || bits < 8 || rate == 0) return fail(error, "read_wav: missing chunks");
  const bool isFloat = (format == 3);
  const bool isPcm = (format == 1);
  if (!isFloat && !isPcm) return fail(error, "read_wav: unsupported format");
  const std::size_t bytesPerSample = static_cast<std::size_t>(bits / 8);
  if (bytesPerSample == 0) return fail(error, "read_wav: bad bit depth");
  const std::size_t frames = dataBytes / (bytesPerSample * static_cast<std::size_t>(channels));
  interleaved.resize(frames * static_cast<std::size_t>(channels));

  for (std::size_t i = 0; i < interleaved.size(); ++i) {
    const uint8_t* p = data + i * bytesPerSample;
    double v = 0.0;
    if (isFloat) {
      if (bits == 32) {
        uint32_t u = get32(p);
        float fv = 0.0f;
        std::memcpy(&fv, &u, sizeof fv);
        v = fv;
      } else if (bits == 64) {
        uint64_t u = static_cast<uint64_t>(get32(p)) | (static_cast<uint64_t>(get32(p + 4)) << 32);
        std::memcpy(&v, &u, sizeof v);
      } else {
        return fail(error, "read_wav: unsupported float depth");
      }
    } else if (bits == 8) {
      v = (static_cast<double>(p[0]) - 128.0) / 128.0;
    } else if (bits == 16) {
      const int16_t s = static_cast<int16_t>(get16(p));
      v = static_cast<double>(s) / 32768.0;
    } else if (bits == 24) {
      int32_t s = static_cast<int32_t>(p[0]) | (static_cast<int32_t>(p[1]) << 8) |
                  (static_cast<int32_t>(p[2]) << 16);
      if (s & 0x800000) s |= ~0xffffff;
      v = static_cast<double>(s) / 8388608.0;
    } else if (bits == 32) {
      const int32_t s = static_cast<int32_t>(get32(p));
      v = static_cast<double>(s) / 2147483648.0;
    } else {
      return fail(error, "read_wav: unsupported bit depth");
    }
    interleaved[i] = v;
  }

  if (info) {
    info->channels = channels;
    info->bits = bits;
    info->sample_rate = static_cast<double>(rate);
    info->frames = frames;
  }
  return true;
}

bool read_wav_mono(const std::string& path, std::vector<double>& mono, WavInfo* info,
                   std::string* error) {
  std::vector<double> interleaved;
  WavInfo local;
  if (!read_wav_raw(path, interleaved, &local, error)) return false;
  mono.assign(local.frames, 0.0);
  for (std::size_t i = 0; i < local.frames; ++i) {
    double sum = 0.0;
    for (int c = 0; c < local.channels; ++c) {
      sum += interleaved[i * static_cast<std::size_t>(local.channels) + static_cast<std::size_t>(c)];
    }
    mono[i] = sum / static_cast<double>(local.channels);
  }
  if (info) *info = local;
  return true;
}

}  // namespace drum
