// drum/spec.h - the shared drum spec.
//
// One Patch describes a whole instrument: six voices, their synthesis/sample
// layers, a drum bus and a 16-step pattern. Agents read and write this same
// struct. Parameter names are stable and used verbatim in JSON, rules files
// and measurement targets.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "drum/json.h"

namespace drum {

enum class VoiceId { Kick, Snare, Clap, Hat, HatOpen, Tom };
inline constexpr int kNumVoices = 6;
inline constexpr int kMaxSampleLayers = 8;

const char* voice_name(VoiceId voice);
const char* voice_label(VoiceId voice);
bool parse_voice(const std::string& name, VoiceId* voice);

struct KickParams {
  bool enabled = true;
  double tune = 50.0;         // fundamental, Hz
  double pitch_amount = 2.2;  // extra pitch above tune at onset (2.2 = 3.2x)
  double pitch_time = 0.03;   // seconds for the pitch drop to settle
  double decay = 0.35;        // seconds to -60 dB
  double knock = 0.3;         // beater/mid layer 0..1
  double click = 0.4;         // click layer 0..1
  double click_tone = 3200.0; // click band centre, Hz
  double sub = 0.0;           // sub-octave layer 0..1 (system weight)
  double drive = 0.4;         // saturation 0..1
  double punch = 0.35;        // transient shaping 0..1
  double gain_db = 0.0;
  double pan = 0.0;
};

struct SnareParams {
  bool enabled = false;
  double tone = 185.0;       // shell fundamental, Hz
  double tone_decay = 0.13;  // seconds to -60 dB
  double noise = 0.7;        // noise layer mix 0..1
  double noise_decay = 0.16;
  double noise_tone = 2800.0;  // noise band centre, Hz
  double noise_q = 0.9;
  double snap = 0.35;        // bright crack layer 0..1
  double drive = 0.3;
  double gain_db = -2.0;
  double pan = 0.0;
};

struct ClapParams {
  bool enabled = false;
  int bursts = 4;          // 1..6 hand claps in the flam
  double spread_ms = 9.0;  // delay between bursts
  double decay = 0.3;      // tail length, seconds to -60 dB
  double tone = 1200.0;    // band centre, Hz
  double q = 0.9;
  double drive = 0.3;
  double gain_db = -4.0;
  double pan = -0.08;
};

struct HatParams {
  bool enabled = false;
  bool fm = false;       // metallic square bank (false) or FM pair (true)
  double decay = 0.06;   // seconds to -60 dB
  double hpf = 8000.0;   // high-pass, Hz
  double drive = 0.2;
  double gain_db = -10.0;
  double pan = 0.18;
};

struct TomParams {
  bool enabled = false;
  double tune = 110.0;
  double pitch_amount = 0.8;
  double pitch_time = 0.04;
  double decay = 0.4;
  double noise = 0.08;  // stick attack 0..1
  double drive = 0.2;
  double gain_db = -3.0;
  double pan = 0.0;
};

struct BusParams {
  double drive = 0.12;      // glue saturation on the mix
  double ceiling_db = -0.3; // soft clip ceiling
  double level_db = 0.0;    // output trim
};

// One imported WAV layered under a synthesized voice. The sample is
// resampled to the engine rate and shaped before mixing; the source file is
// never modified on disk.
struct SampleLayer {
  std::string path;
  bool enabled = true;
  double gain_db = -3.0;
  double pitch = 0.0;      // semitones; resampled pitch shift (changes duration)
  double offset_ms = 0.0;  // source slice start; skip into source before rendering
  double end_ms = 0.0;     // source slice end in milliseconds; 0 = source end
  double stretch = 1.0;    // independent output duration multiplier; pitch-preserving
  double delay_ms = 0.0;   // placement relative to the voice onset
  double decay = 0.0;      // 0 = keep the tail; >0 forces a -60 dB time
  double tone = 0.0;       // -1 darker, +1 thinner/brighter, 0 bypass
  double drive = 0.0;      // 0..1
  double transient = 0.0;  // 0..1 attack emphasis
  bool reverse = false;
};

// Synthesis/sample balance for one voice. The synth layer is always rendered;
// synth_db sets its level relative to the sample layers before the blend is
// peak-normalized.
struct VoiceMix {
  double synth_db = 0.0;
  std::vector<SampleLayer> samples;
};

struct Pattern {
  int bars = 4;
  double swing = 0.0;     // 0..0.6
  double humanize = 0.05; // 0..0.4
  std::array<uint8_t, 16> kick{};
  std::array<uint8_t, 16> snare{};
  std::array<uint8_t, 16> clap{};
  std::array<uint8_t, 16> hat{};
  std::array<uint8_t, 16> hat_open{};
  std::array<uint8_t, 16> tom{};

  bool anyHits() const;
};

struct Patch {
  std::string name = "init";
  std::string label = "Init Kick";
  std::string genre = "edm";
  std::string role = "oneshot";  // "oneshot" or "kit"
  uint64_t seed = 1;
  double bpm = 120.0;

  KickParams kick;
  SnareParams snare;
  ClapParams clap;
  HatParams hat;
  HatParams hat_open;
  TomParams tom;
  BusParams bus;
  std::array<VoiceMix, kNumVoices> layers;
  Pattern pattern;

  Json to_json() const;
  static Patch from_json(const Json& json);

  // Clamps every parameter into a safe, buildable range.
  void sanitize();

  bool has_voice(VoiceId voice) const;
  void set_voice_enabled(VoiceId voice, bool enabled);
  void set_voice_gain_db(VoiceId voice, double db);
  VoiceId primary_voice() const;
  bool anyEnabled() const;
};

}  // namespace drum
