#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace mpc3000 {

// Adapted from MAME l7a1045_l6028_dsp_a (BSD-3-Clause; R. Belmont, O. Galibert).
// This is a clean-room interface + ported algorithm for the engine; it removes
// MAME device/framework dependencies. Keep attribution when modifying.
class Dsp {
public:
  static constexpr int kVoices = 32;
  static constexpr int kRegsPerVoice = 16;
  static constexpr uint32_t kWaveBytes = 128u * 1024u * 1024u;

  Dsp();
  ~Dsp();

  void reset();
  void setSampleRate(double sampleRate);

  // 16-bit register access as seen by the V53 CPU (offset 0x0..0xF from 0x60).
  uint16_t readReg(uint16_t portOffset);
  void writeReg(uint16_t portOffset, uint16_t value);

  uint16_t dmaRead16();
  void dmaWrite16(uint16_t value);

  // Renders interleaved stereo into out (frames * 2 floats).
  // Optional per-voice send taps: sendBuffersMono is planar [bus * frames + j],
  // sendBufferCount buses (MAME L7A1045 exposes 8 discrete outs; dest 0xF = none).
  // Buffers are cleared and then accumulated into.
  // Optional per-channel routing: if voiceChannelMap and perChannelInterleaved are set,
  // each voice renders into perChannelInterleaved[ch * frames * 2 + ...] (cleared).
  // Master out still receives the sum unless sumToMaster is false.
  void render(float* outInterleavedStereo, int frames,
              float* sendBuffersMono = nullptr, int sendBufferCount = 0,
              const int* voiceChannelMap = nullptr,
              float* perChannelInterleaved = nullptr, int numChannels = 0,
              bool sumToMaster = true);
  void setVoiceFilterMode(int voice, uint8_t mode) { if (voice >= 0 && voice < kVoices) m_voice[size_t(voice)].flt_mode = mode; }

  /**
     Selects the per-voice filter topology.
       0 = Authentic: fixed-point Chamberlin SVF (hardware reference path).
       1 = Enhanced: 2x-oversampled TPT/ZDF SVF with the same cutoff/resonance
           registers. Cleaner near Nyquist and at high resonance; the
           authentic path remains bit-identical when this is 0.
  */
  void setFilterQuality(int quality) { m_filterQuality = quality != 0 ? 1 : 0; }
  int filterQuality() const { return m_filterQuality; }

  /** Re-points a voice's filter registers immediately, even while a filter
      envelope sweep is in flight (the plain register-5 write is ignored
      mid-sweep). A topology switch has to reach a note that already sounds.
  */
  void retargetVoiceFilter(int voice, uint16_t freqWord, uint8_t resonance);

  void setVoiceSend2(int voice, uint8_t dest, uint8_t level) {
    if (voice < 0 || voice >= kVoices) return;
    m_voice[size_t(voice)].send2_dest = dest;
    m_voice[size_t(voice)].send2_level = level;
  }
  /** Updates both aux send destinations/levels without touching voice volume/envelope. */
  void setVoiceSends(int voice, uint8_t dest, uint8_t level, uint8_t dest2, uint8_t level2) {
    if (voice < 0 || voice >= kVoices) return;
    auto& v = m_voice[size_t(voice)];
    v.send_dest = dest;
    v.send_level = level;
    v.send2_dest = dest2;
    v.send2_level = level2;
  }

  uint8_t* waveData() { return m_wave.data(); }
  const uint8_t* waveData() const { return m_wave.data(); }
  size_t waveSize() const { return m_wave.size(); }

  uint8_t* romData() { return m_rom.data(); }
  const uint8_t* romData() const { return m_rom.data(); }

  // Debug/testing helper for the 16-bit RAM and 12-bit ROM decoders.
  int32_t debugReadSample(uint8_t sampleType, uint32_t address) const {
    return read_sample(sampleType, address);
  }

  // Debug/introspection helpers
  uint32_t keyMask() const { return m_key; }
  uint32_t loopStart(int ch) const { return m_voice[ch].loop_start; }
  uint32_t voiceEnd(int ch) const { return m_voice[ch].end; }
  uint32_t voiceStep(int ch) const { return m_voice[ch].step; }

private:
  struct Voice {
    uint32_t loop_start = 0;
    uint32_t start = 0;
    uint32_t end = 0;
    uint32_t step = 0;
    uint32_t pos = 0;
    uint32_t frac = 0;
    std::array<uint32_t, 3> sample_history{};
    uint8_t history_count = 0;
    uint16_t l_volume = 0;
    uint16_t r_volume = 0;
    uint16_t env_volume = 0;
    uint16_t env_target = 0;
    uint16_t env_step = 0;
    uint32_t env_pos = 0;
    uint16_t flt_freq = 0;
    uint16_t flt_target = 0;
    uint16_t flt_step = 0;
    uint32_t flt_pos = 0;
    uint8_t flt_resonance = 0;
    uint8_t flt_mode = 0; // 0=LP,1=HP,2=BP,3=Off
    int32_t b = 0;
    int32_t l = 0;
    // Enhanced (TPT/ZDF) filter state. Unused in authentic mode.
    float tpt_z1 = 0.0f;
    float tpt_z2 = 0.0f;
    float tpt_prev = 0.0f;
    uint8_t send_dest = 0;
    uint8_t send_level = 0;
    uint8_t send2_dest = 0x0F;
    uint8_t send2_level = 0;
    uint8_t sample_type = 0;
  };

  void advance_history(Voice& voice, uint32_t address, uint32_t count);
  int32_t read_sample(uint8_t sample_type, uint32_t address) const;
  int32_t interpolated_sample(const Voice& voice, uint32_t address, uint32_t frac) const;
  void recalc_loop_start(Voice& vptr);

  uint16_t voice_select_r();
  void voice_select_w(uint16_t data);
  uint16_t voiceregs_r(uint16_t offset);
  void voiceregs_w(uint16_t offset, uint16_t data);
  uint16_t control_r() const { return m_control; }
  void control_w(uint16_t data);
  void atomic_w(uint16_t data);

  double m_sampleRate = 44100.0;
  int m_filterQuality = 0; // 0 = authentic Chamberlin, 1 = enhanced TPT
  uint16_t m_control = 0;
  uint32_t m_key = 0;
  uint8_t m_cur_channel = 0;
  uint8_t m_cur_register = 0;
  std::array<Voice, kVoices> m_voice{};
  std::array<std::array<uint64_t, kVoices>, kRegsPerVoice> m_regs{};
  std::vector<uint8_t> m_wave;
  std::vector<uint8_t> m_rom;
};
} // namespace mpc3000
