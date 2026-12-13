#include "mpc3000/dsp.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numbers>

namespace mpc3000 {
namespace {

// Windowed-sinc coefficients adapted from MAME l7a1045_l6028_dsp_a.cpp (BSD-3).
const std::array<std::array<int32_t, 8>, 0x1000> kInterp = [] {
  std::array<std::array<int32_t, 8>, 0x1000> result{};
  result[0][3] = 1 << 30;
  for (int phase = 1; phase <= 0x800; phase++) {
    std::array<double, 8> weights{};
    double total = 0.0;
    for (int tap = 0; tap < 8; tap++) {
      const double x = std::numbers::pi * (double(phase) / 0x1000 - (tap - 3));
      weights[tap] = (std::sin(x) / x) * (1.0 + std::cos(x / 4.0)) / 2.0;
      total += weights[tap];
    }
    int32_t residual = 1 << 30;
    for (int tap = 0; tap < 8; tap++) {
      result[phase][tap] = (phase == 0x800 && tap >= 4)
                               ? result[phase][7 - tap]
                               : int32_t(std::lround(weights[tap] * (1 << 30) / total));
      residual -= result[phase][tap];
    }
    if (phase == 0x800) {
      result[phase][3] += residual / 2;
      result[phase][4] += residual / 2;
    } else {
      result[phase][3] += residual;
      for (int tap = 0; tap < 8; tap++)
        result[0x1000 - phase][7 - tap] = result[phase][tap];
    }
  }
  return result;
}();

constexpr int kControlDmaStart = 6;
constexpr int kControlKeyOn = 8;
// MAME L7A1045 individual output remap: dest 0-7 maps to physical outs 0-7.
constexpr int kSendChannelRemap[8] = {3, 1, 7, 5, 2, 0, 6, 4};

inline uint16_t read_u16le(const std::vector<uint8_t>& buf, uint32_t byteOffset) {
  if (byteOffset + 1 >= buf.size()) return 0;
  return uint16_t(buf[byteOffset]) | (uint16_t(buf[byteOffset + 1]) << 8);
}
inline void write_u16le(std::vector<uint8_t>& buf, uint32_t byteOffset, uint16_t v) {
  if (byteOffset + 1 >= buf.size()) return;
  buf[byteOffset] = uint8_t(v & 0xff);
  buf[byteOffset + 1] = uint8_t((v >> 8) & 0xff);
}

} // namespace

Dsp::Dsp() : m_wave(kWaveBytes, 0), m_rom(1u << 20, 0) {}
Dsp::~Dsp() = default;

void Dsp::reset() {
  m_control = 0;
  m_key = 0;
  m_cur_channel = 0;
  m_cur_register = 0;
  for (auto& v : m_voice) v = Voice{};
  for (auto& r : m_regs) r.fill(0);
  std::fill(m_wave.begin(), m_wave.end(), uint8_t{0});
}

void Dsp::setSampleRate(double sampleRate) {
  if (sampleRate > 0.0) m_sampleRate = sampleRate;
}

uint16_t Dsp::readReg(uint16_t portOffset) {
  const uint16_t off = portOffset & 0x0F;
  if (off <= 0x1) return 0; // voice select is write-only in effect
  if (off >= 0x2 && off <= 0x7) return voiceregs_r((off - 2) / 2);
  if (off == 0x8 || off == 0x9) return control_r();
  return 0;
}

void Dsp::writeReg(uint16_t portOffset, uint16_t value) {
  const uint16_t off = portOffset & 0x0F;
  if (off <= 0x1) { voice_select_w(value); return; }
  if (off >= 0x2 && off <= 0x7) { voiceregs_w((off - 2) / 2, value); return; }
  if (off == 0x8 || off == 0x9) { control_w(value); return; }
  if (off == 0xC || off == 0xD) { atomic_w(value); return; }
}

void Dsp::retargetVoiceFilter(int voice, uint16_t freqWord, uint8_t resonance) {
  if (voice < 0 || voice >= kVoices) return;
  // Clear the sweep position first: case 5 only latches flt_freq while
  // flt_pos == 0, and a live topology switch must not wait for the old filter
  // envelope to finish (with step 0 it would never finish at the new target).
  Voice& v = m_voice[size_t(voice)];
  v.flt_pos = 0;
  v.flt_step = 0;
  const uint16_t hi = uint16_t(freqWord | resonance);
  // Registers 5 and 6 hold the same word (cutoff | resonance) in bits 16-31,
  // with register 6's low word carrying the sweep step (0 = jump to target).
  const uint16_t ch = uint16_t(voice & 0x1f);
  writeReg(0x0, uint16_t((5 << 8) | ch));
  writeReg(0x2, 0);
  writeReg(0x4, hi);
  writeReg(0x6, 0);
  writeReg(0x0, uint16_t((6 << 8) | ch));
  writeReg(0x2, 0);
  writeReg(0x4, hi);
  writeReg(0x6, 0);
}

void Dsp::voice_select_w(uint16_t data) {
  // Lower byte selects channel, upper byte selects register (MAME behavior).
  m_cur_channel = data & 0x1f;
  m_cur_register = (data >> 8) & 0x0f;
}

uint16_t Dsp::voiceregs_r(uint16_t offset) {
  const Voice& v = m_voice[m_cur_channel];
  switch (m_cur_register) {
    case 0: { // Start / current position readback
      const uint32_t current_addr = v.start + v.pos;
      uint64_t reg = m_regs[0][m_cur_channel];
      reg &= 0xfff0'0000'0000ULL;
      reg |= (uint64_t(current_addr) << 12);
      reg |= (v.frac & 0x0fff);
      m_regs[0][m_cur_channel] = reg;
    } break;
    case 3:
      m_regs[3][m_cur_channel] &= 0xffff'0000'ffffULL;
      m_regs[3][m_cur_channel] |= (uint64_t(v.env_volume) << 16);
      break;
    case 5:
      m_regs[5][m_cur_channel] &= 0xffff'0000'ffffULL;
      m_regs[5][m_cur_channel] |= (uint64_t(v.flt_freq) << 16);
      break;
    default:
      break;
  }
  return uint16_t((m_regs[m_cur_register][m_cur_channel] >> (offset * 16)) & 0xffff);
}

void Dsp::voiceregs_w(uint16_t offset, uint16_t data) {
  Voice& v = m_voice[m_cur_channel];
  const uint64_t offset_mask[3] = {0xffff'ffff'0000ULL, 0xffff'0000'ffffULL, 0x0000'ffff'ffffULL};
  m_regs[m_cur_register][m_cur_channel] &= offset_mask[offset];
  m_regs[m_cur_register][m_cur_channel] |= (uint64_t(data) << (offset * 16));

  switch (m_cur_register) {
    case 0: // start
      v.start = (m_regs[0][m_cur_channel] >> 12) & 0x00ff'ffff;
      v.sample_type = uint8_t((m_regs[0][m_cur_channel] >> 36) & 0xf);
      v.pos = 0; v.frac = 0; v.history_count = 0; v.env_pos = 0; v.flt_pos = 0; v.l = v.b = 0;
      if (offset == 2) m_regs[2][m_cur_channel] = 0;
      break;
    case 1: // end/pitch
      v.end = (m_regs[1][m_cur_channel] >> 12) & 0x00ff'fff0;
      v.step = uint32_t(m_regs[1][m_cur_channel] & 0xffff);
      if (offset == 2) recalc_loop_start(v);
      break;
    case 2:
      recalc_loop_start(v);
      break;
    case 3:
      v.env_volume = uint16_t((m_regs[3][m_cur_channel] & 0xffff'0000ULL) >> 16);
      v.env_pos = 0;
      if (offset == 0 && data == 0) m_key &= ~(1u << m_cur_channel);
      break;
    case 4:
      v.env_target = uint16_t((m_regs[4][m_cur_channel] & 0xffff'0000ULL) >> 16);
      v.env_step = uint16_t(m_regs[4][m_cur_channel] & 0xffff);
      break;
    case 5:
      if (v.flt_pos == 0) v.flt_freq = uint16_t((m_regs[5][m_cur_channel] & 0xffff'0000ULL) >> 16);
      break;
    case 6:
      v.flt_target = uint16_t((m_regs[6][m_cur_channel] & 0xfff0'0000ULL) >> 16);
      v.flt_resonance = uint8_t((m_regs[6][m_cur_channel] & 0x000f'0000ULL) >> 16);
      v.flt_step = uint16_t(m_regs[6][m_cur_channel] & 0xffff);
      break;
    case 7:
      v.r_volume = uint16_t(m_regs[7][m_cur_channel] & 0xff);
      v.l_volume = uint16_t((m_regs[7][m_cur_channel] >> 8) & 0xff);
      v.send_dest = uint8_t((m_regs[7][m_cur_channel] >> 16) & 0xff);
      v.send_level = uint8_t((m_regs[7][m_cur_channel] >> 24) & 0xff);
      break;
    default:
      break;
  }
}

void Dsp::recalc_loop_start(Voice& vptr) {
  if ((m_regs[1][m_cur_channel] >> (8 + 32)) & 1ULL) {
    const uint32_t length = vptr.end - vptr.start;
    uint32_t ls = uint32_t((m_regs[2][m_cur_channel] & 0xffff'f000ULL) >> 12);
    ls |= uint32_t((m_regs[2][m_cur_channel] & 0x000fULL) << 20);
    ls = vptr.end - ls;
    if (ls > length) ls = length;
    vptr.loop_start = ls;
  } else {
    const uint32_t multiplier = (((uint32_t(m_regs[2][m_cur_channel] & 0xffff'0000ULL) >> 16) ^ 0xffffu) + 1u) & 0xffffu;
    const uint32_t base = uint32_t(m_regs[2][m_cur_channel] & 0xffffu);
    vptr.loop_start = (base * multiplier) >> 12;
  }
}

void Dsp::control_w(uint16_t data) {
  m_control = data;
  if (data & (1u << kControlKeyOn)) {
    Voice& v = m_voice[m_cur_channel];
    v.frac = 0; v.pos = 0; v.history_count = 0; v.flt_pos = 0; v.l = v.b = 0; v.env_pos = 0;
    m_key |= 1u << m_cur_channel;
    recalc_loop_start(v);
  }
  // DMA start/stop is modeled as no-op for now; DMA is driven by explicit calls.
}

void Dsp::atomic_w(uint16_t /*data*/) {
  m_regs[m_cur_register][m_cur_channel] = 0;
}

void Dsp::advance_history(Voice& voice, uint32_t address, uint32_t count) {
  if (count >= 3) {
    for (int i = 0; i < 3; i++) voice.sample_history[i] = address + count - 1 - i;
    voice.history_count = 3;
  } else {
    for (uint32_t i = 0; i < count; i++) {
      voice.sample_history[2] = voice.sample_history[1];
      voice.sample_history[1] = voice.sample_history[0];
      voice.sample_history[0] = address + i;
      voice.history_count = uint8_t(std::min<int>(voice.history_count + 1, 3));
    }
  }
}

int32_t Dsp::read_sample(uint8_t sample_type, uint32_t address) const {
  if (sample_type == 0) {
    return int16_t(read_u16le(m_wave, address << 1));
  }
  if (address < m_rom.size()) {
    const uint8_t data = m_rom[address];
    const int32_t mantissa = int32_t(data >> 2) - ((data & 0x80) ? 0x40 : 0);
    return mantissa * (1 << (4 + 2 * (~data & 3)));
  }
  return 0;
}

int32_t Dsp::interpolated_sample(const Voice& voice, uint32_t address, uint32_t frac) const {
  if (voice.sample_type > 1) return 0;
  const int32_t sample = read_sample(voice.sample_type, address);
  if (!frac) return sample;

  const uint32_t loop_length = voice.loop_start;
  const bool valid_loop = (voice.end > voice.start) && loop_length && (loop_length <= voice.end - voice.start);
  if (address < voice.start || address >= voice.end || (!valid_loop && (voice.end - address <= 4))) {
    return sample;
  }

  const auto& coefficients = kInterp[frac];
  int64_t result = int64_t(sample) * coefficients[3];
  for (int i = 0; i < voice.history_count; i++) {
    result += int64_t(read_sample(voice.sample_type, voice.sample_history[i])) * coefficients[2 - i];
  }
  for (int i = 4; i < 8; i++) {
    if (++address == voice.end) address = voice.end - loop_length;
    result += int64_t(read_sample(voice.sample_type, address)) * coefficients[i];
  }
  return (result < 0) ? -int32_t((-result + (int64_t(1) << 29)) >> 30)
                      : int32_t((result + (int64_t(1) << 29)) >> 30);
}

uint16_t Dsp::dmaRead16() {
  Voice& v = m_voice[0];
  const uint32_t byteoffs = (v.start << 1) + (v.pos << 1);
  v.pos++;
  v.history_count = 0;
  if (v.sample_type == 1) return read_u16le(m_rom, byteoffs);
  return read_u16le(m_wave, byteoffs);
}

void Dsp::dmaWrite16(uint16_t data) {
  Voice& v = m_voice[0];
  const uint32_t byteoffs = (v.start << 1) + (v.pos << 1);
  if (v.sample_type == 1) write_u16le(m_rom, byteoffs, data);
  else write_u16le(m_wave, byteoffs, data);
  v.pos++;
  v.history_count = 0;
}

void Dsp::render(float* outInterleavedStereo, int frames,
                 float* sendBuffersMono, int sendBufferCount,
                 const int* voiceChannelMap,
                 float* perChannelInterleaved, int numChannels,
                 bool sumToMaster) {
  if (!outInterleavedStereo || frames <= 0) return;
  std::fill(outInterleavedStereo, outInterleavedStereo + frames * 2, 0.0f);
  if (sendBuffersMono && sendBufferCount > 0)
    std::fill(sendBuffersMono, sendBuffersMono + size_t(sendBufferCount) * size_t(frames), 0.0f);
  const bool routePerChannel = voiceChannelMap != nullptr && perChannelInterleaved != nullptr && numChannels > 0;
  if (routePerChannel)
    std::fill(perChannelInterleaved, perChannelInterleaved + size_t(numChannels) * size_t(frames) * 2, 0.0f);

  for (int i = 0; i < kVoices; i++) {
    if ((m_key & (1u << i)) == 0) continue;
    Voice& v = m_voice[i];
    const uint32_t start = v.start;
    const uint32_t end = v.end;
    const uint32_t step = v.step;
    uint32_t pos = v.pos;
    uint32_t frac = v.frac;
    const int voiceCh = routePerChannel ? voiceChannelMap[i] : -1;
    float* dst = outInterleavedStereo;
    if (routePerChannel && voiceCh >= 0 && voiceCh < numChannels)
      dst = perChannelInterleaved + size_t(voiceCh) * size_t(frames) * 2;

    for (int j = 0; j < frames; j++) {
      const uint32_t previous_address = start + pos;
      const uint32_t advance = frac >> 12;
      pos += advance;
      frac &= 0xfff;

      if ((end > start) && ((start + pos) >= end)) {
        if (previous_address < end) advance_history(v, previous_address, end - previous_address);
        else v.history_count = 0;
        pos = (v.end - v.start) - v.loop_start;
      } else {
        advance_history(v, previous_address, advance);
      }

      const int32_t sample = interpolated_sample(v, start + pos, frac);
      frac += step;

      // envelope
      v.env_pos += v.env_step;
      const int env_steps = int(v.env_pos / 0x100);
      if (env_steps > 0) {
        if (v.env_volume < v.env_target) v.env_volume = uint16_t(v.env_volume + std::min(env_steps, int(v.env_target - v.env_volume)));
        else if (v.env_volume > v.env_target) v.env_volume = uint16_t(v.env_volume - std::min(env_steps, int(v.env_volume - v.env_target)));
      }
      v.env_pos &= 0xff;

      // filter envelope
      v.flt_pos += v.flt_step;
      const int flt_steps = int(v.flt_pos / 0x100);
      if (flt_steps > 0) {
        if (v.flt_freq < v.flt_target) v.flt_freq = uint16_t(v.flt_freq + std::min(flt_steps, int(v.flt_target - v.flt_freq)));
        else if (v.flt_freq > v.flt_target) v.flt_freq = uint16_t(v.flt_freq - std::min(flt_steps, int(v.flt_freq - v.flt_target)));
      }
      v.flt_pos &= 0xff;

      // chamberlin SVF: compute h/b/l, then select output mode
      const int64_t h = int64_t(sample) - v.l - v.b + ((int64_t(v.flt_resonance) * v.b) >> 4);
      // Fixed-point SVF state can exceed int32 range at high resonance; wrap in
      // unsigned arithmetic so it is defined (two's complement) instead of
      // signed-overflow UB (caught by UBSan in the Linux CI).
      const int32_t b_step = int32_t((int64_t(v.flt_freq) * h) >> 15);
      v.b = int32_t(uint32_t(v.b) + uint32_t(b_step));
      const int32_t l_step = int32_t((int64_t(v.flt_freq) * v.b) >> 15);
      v.l = int32_t(uint32_t(v.l) + uint32_t(l_step));
      int32_t fout = v.l;
      switch (v.flt_mode) {
        case 1: fout = int32_t(std::clamp<int64_t>(h, -2147483648LL, 2147483647LL)); break; // highpass
        case 2: fout = v.b; break; // bandpass
        case 3: fout = sample; break; // off
        default: fout = v.l; break; // lowpass
      }

      // Enhanced mode: 2x-oversampled TPT/ZDF SVF using the same fixed-point
      // cut-off register. f = 2*sin(pi*fc/fs) in the authentic path, so at 2x
      // g = tan(asin(f/2)/2) = u/(1+sqrt(1-u^2)) with u = f/2. That holds for
      // u < 1, so the whole register maps right up to Nyquist; the topology is
      // unconditionally stable, so unlike the Chamberlin loop it needs no clamp.
      if (m_filterQuality != 0 && v.flt_mode != 3) {
        const float fNorm = std::clamp(float(v.flt_freq) / 32768.0f, 0.0f, 1.9999f);
        const float u = 0.5f * fNorm;
        const float g = u / (1.0f + std::sqrt(std::max(0.0f, 1.0f - u * u)));
        const float k = 2.0f * (1.0f - 0.95f * (float(v.flt_resonance) / 15.0f));
        const float a1 = 1.0f / (1.0f + g * (g + k));
        const float a2 = g * a1;
        const float a3 = g * a2;
        const float x1 = float(sample);
        const float x0 = v.tpt_prev;
        float acc = 0.0f;
        for (int sub = 0; sub < 2; ++sub) {
          const float x = (sub == 0) ? 0.5f * (x0 + x1) : x1;
          const float v3 = x - v.tpt_z2;
          const float v1 = a1 * v.tpt_z1 + a2 * v3;
          const float v2 = v.tpt_z2 + a2 * v.tpt_z1 + a3 * v3;
          v.tpt_z1 = 2.0f * v1 - v.tpt_z1;
          v.tpt_z2 = 2.0f * v2 - v.tpt_z2;
          acc += (v.flt_mode == 1) ? (x - k * v1 - v2) : (v.flt_mode == 2 ? v1 : v2);
        }
        v.tpt_prev = x1;
        const float y = acc * 0.5f;
        if (std::isfinite(y)) {
          fout = int32_t(std::clamp(y, -2147483648.0f, 2147483647.0f));
        } else {
          v.tpt_z1 = v.tpt_z2 = v.tpt_prev = 0.0f;
          fout = sample;
        }
      }

      const int64_t left = (int64_t(fout) * (int64_t(v.l_volume) * int64_t(v.env_volume))) >> 24;
      const int64_t right = (int64_t(fout) * (int64_t(v.r_volume) * int64_t(v.env_volume))) >> 24;
      const float lf = float(left) / 32768.0f;
      const float rf = float(right) / 32768.0f;
      dst[j * 2] += lf;
      dst[j * 2 + 1] += rf;
      if (routePerChannel && sumToMaster && dst != outInterleavedStereo) {
        outInterleavedStereo[j * 2] += lf;
        outInterleavedStereo[j * 2 + 1] += rf;
      }

      if (sendBuffersMono && sendBufferCount > 0 && v.send_level > 0) {
        const int dest = v.send_dest & 0xf;
        if (dest != 0xf) {
          const int bus = (dest < 8) ? kSendChannelRemap[dest] : -1;
          if (bus >= 0 && bus < sendBufferCount) {
            // Same levelling as the dry mix, then the send amount: a full
            // send is one copy of the voice, never hotter. The tap is the
            // post-pan voice summed to mono, so a hard-panned voice sends
            // its full level, not half of it. The voice itself can leave the
            // filter far above full scale before the output clamp, so the tap
            // is bounded to full scale first; otherwise one full send alone
            // drove the master hard into its ceiling.
            const float mono = std::clamp(lf + rf, -1.0f, 1.0f);
            sendBuffersMono[size_t(bus) * size_t(frames) + size_t(j)] +=
                mono * (float(v.send_level) / 255.0f);
          }
        }
      }
      if (sendBuffersMono && sendBufferCount > 0 && v.send2_level > 0) {
        const int dest2 = v.send2_dest & 0xf;
        if (dest2 != 0xf) {
          const int bus2 = (dest2 < 8) ? kSendChannelRemap[dest2] : -1;
          if (bus2 >= 0 && bus2 < sendBufferCount) {
            const float mono2 = std::clamp(lf + rf, -1.0f, 1.0f);
            sendBuffersMono[size_t(bus2) * size_t(frames) + size_t(j)] +=
                mono2 * (float(v.send2_level) / 255.0f);
          }
        }
      }
    }

    v.pos = pos;
    v.frac = frac;
  }

  if (routePerChannel) {
    for (int i = 0; i < numChannels * frames * 2; ++i)
      perChannelInterleaved[i] = std::clamp(perChannelInterleaved[i], -4.0f, 4.0f);
  }
  // Safety clamp: keep the plugin from ever handing the host an unbounded buffer.
  for (int i = 0; i < frames * 2; i++) {
    outInterleavedStereo[i] = std::clamp(outInterleavedStereo[i], -1.0f, 1.0f);
  }
}

} // namespace mpc3000
