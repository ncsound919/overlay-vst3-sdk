#include "drum/spec.h"

#include <algorithm>
#include <cmath>

#include "drum/dsp.h"

namespace drum {
namespace {

double readNum(const Json& obj, const char* key, double fallback) {
  const Json* v = obj.find(key);
  return (v && v->isNumber()) ? v->asNum() : fallback;
}

int readIntClamped(const Json& obj, const char* key, int fallback, int lo, int hi) {
  const double raw = readNum(obj, key, static_cast<double>(fallback));
  if (!std::isfinite(raw)) return fallback;
  if (raw < static_cast<double>(lo)) return lo;
  if (raw > static_cast<double>(hi)) return hi;
  return static_cast<int>(raw);  // raw is finite and inside integer bounds
}

bool readBool(const Json& obj, const char* key, bool fallback) {
  const Json* v = obj.find(key);
  return (v && v->isBool()) ? v->asBool() : fallback;
}

std::string readStr(const Json& obj, const char* key, const std::string& fallback) {
  const Json* v = obj.find(key);
  return (v && v->isString()) ? v->asStr() : fallback;
}

Json stepsJson(const std::array<uint8_t, 16>& steps) {
  Json out;
  for (const uint8_t s : steps) out.push(Json(static_cast<int>(s)));
  return out;
}

void readSteps(const Json& obj, const char* key, std::array<uint8_t, 16>& steps) {
  const Json* v = obj.find(key);
  if (!v || !v->isArray()) return;
  const Json::Array& rows = v->arr();
  for (std::size_t i = 0; i < steps.size() && i < rows.size(); ++i) {
    steps[i] = rows[i].asNum() != 0.0 ? 1 : 0;
  }
}

Json kickJson(const KickParams& p) {
  Json o;
  o["enabled"] = p.enabled;
  o["tune"] = p.tune;
  o["pitch_amount"] = p.pitch_amount;
  o["pitch_time"] = p.pitch_time;
  o["decay"] = p.decay;
  o["knock"] = p.knock;
  o["click"] = p.click;
  o["click_tone"] = p.click_tone;
  o["sub"] = p.sub;
  o["drive"] = p.drive;
  o["punch"] = p.punch;
  o["gain_db"] = p.gain_db;
  o["pan"] = p.pan;
  return o;
}

Json snareJson(const SnareParams& p) {
  Json o;
  o["enabled"] = p.enabled;
  o["tone"] = p.tone;
  o["tone_decay"] = p.tone_decay;
  o["noise"] = p.noise;
  o["noise_decay"] = p.noise_decay;
  o["noise_tone"] = p.noise_tone;
  o["noise_q"] = p.noise_q;
  o["snap"] = p.snap;
  o["drive"] = p.drive;
  o["gain_db"] = p.gain_db;
  o["pan"] = p.pan;
  return o;
}

Json clapJson(const ClapParams& p) {
  Json o;
  o["enabled"] = p.enabled;
  o["bursts"] = p.bursts;
  o["spread_ms"] = p.spread_ms;
  o["decay"] = p.decay;
  o["tone"] = p.tone;
  o["q"] = p.q;
  o["drive"] = p.drive;
  o["gain_db"] = p.gain_db;
  o["pan"] = p.pan;
  return o;
}

Json hatJson(const HatParams& p) {
  Json o;
  o["enabled"] = p.enabled;
  o["fm"] = p.fm;
  o["decay"] = p.decay;
  o["hpf"] = p.hpf;
  o["drive"] = p.drive;
  o["gain_db"] = p.gain_db;
  o["pan"] = p.pan;
  return o;
}

Json tomJson(const TomParams& p) {
  Json o;
  o["enabled"] = p.enabled;
  o["tune"] = p.tune;
  o["pitch_amount"] = p.pitch_amount;
  o["pitch_time"] = p.pitch_time;
  o["decay"] = p.decay;
  o["noise"] = p.noise;
  o["drive"] = p.drive;
  o["gain_db"] = p.gain_db;
  o["pan"] = p.pan;
  return o;
}

Json sampleLayerJson(const SampleLayer& s) {
  Json o;
  o["path"] = s.path;
  o["enabled"] = s.enabled;
  o["gain_db"] = s.gain_db;
  o["pitch"] = s.pitch;
  o["offset_ms"] = s.offset_ms;
  o["end_ms"] = s.end_ms;
  o["stretch"] = s.stretch;
  o["delay_ms"] = s.delay_ms;
  o["decay"] = s.decay;
  o["tone"] = s.tone;
  o["drive"] = s.drive;
  o["transient"] = s.transient;
  o["reverse"] = s.reverse;
  return o;
}

Json voiceLayersJson(const Patch& patch) {
  Json mix;
  for (int i = 0; i < kNumVoices; ++i) {
    const VoiceMix& m = patch.layers[static_cast<std::size_t>(i)];
    if (m.synth_db == 0.0 && m.samples.empty()) continue;
    Json voice;
    voice["synth_db"] = m.synth_db;
    Json samples;
    for (const SampleLayer& s : m.samples) samples.push(sampleLayerJson(s));
    voice["samples"] = samples;
    mix[voice_name(static_cast<VoiceId>(i))] = voice;
  }
  return mix;
}

Json patternJson(const Pattern& p) {
  Json o;
  o["bars"] = p.bars;
  o["swing"] = p.swing;
  o["humanize"] = p.humanize;
  o["kick"] = stepsJson(p.kick);
  o["snare"] = stepsJson(p.snare);
  o["clap"] = stepsJson(p.clap);
  o["hat"] = stepsJson(p.hat);
  o["hat_open"] = stepsJson(p.hat_open);
  o["tom"] = stepsJson(p.tom);
  return o;
}

}  // namespace

const char* voice_name(VoiceId voice) {
  switch (voice) {
    case VoiceId::Kick: return "kick";
    case VoiceId::Snare: return "snare";
    case VoiceId::Clap: return "clap";
    case VoiceId::Hat: return "hat";
    case VoiceId::HatOpen: return "hat_open";
    case VoiceId::Tom: return "tom";
  }
  return "kick";
}

const char* voice_label(VoiceId voice) {
  switch (voice) {
    case VoiceId::Kick: return "Kick";
    case VoiceId::Snare: return "Snare";
    case VoiceId::Clap: return "Clap";
    case VoiceId::Hat: return "Closed Hat";
    case VoiceId::HatOpen: return "Open Hat";
    case VoiceId::Tom: return "Tom";
  }
  return "Kick";
}

bool parse_voice(const std::string& name, VoiceId* voice) {
  for (int i = 0; i < kNumVoices; ++i) {
    const auto id = static_cast<VoiceId>(i);
    if (name == voice_name(id)) {
      if (voice) *voice = id;
      return true;
    }
  }
  return false;
}

bool Pattern::anyHits() const {
  for (int i = 0; i < 16; ++i) {
    if (kick[static_cast<std::size_t>(i)] || snare[static_cast<std::size_t>(i)] ||
        clap[static_cast<std::size_t>(i)] || hat[static_cast<std::size_t>(i)] ||
        hat_open[static_cast<std::size_t>(i)] || tom[static_cast<std::size_t>(i)]) {
      return true;
    }
  }
  return false;
}

Json Patch::to_json() const {
  Json o;
  o["name"] = name;
  o["label"] = label;
  o["genre"] = genre;
  o["role"] = role;
  o["seed"] = static_cast<int>(seed & 0x7fffffff);
  o["bpm"] = bpm;
  o["kick"] = kickJson(kick);
  o["snare"] = snareJson(snare);
  o["clap"] = clapJson(clap);
  o["hat"] = hatJson(hat);
  o["hat_open"] = hatJson(hat_open);
  o["tom"] = tomJson(tom);
  o["bus"] = Json();
  o["bus"]["drive"] = bus.drive;
  o["bus"]["ceiling_db"] = bus.ceiling_db;
  o["bus"]["level_db"] = bus.level_db;
  const Json mix = voiceLayersJson(*this);
  if (mix.isObject()) o["mix"] = mix;
  o["pattern"] = patternJson(pattern);
  return o;
}

Patch Patch::from_json(const Json& root) {
  Patch patch;
  if (!root.isObject()) return patch;

  patch.name = readStr(root, "name", patch.name);
  patch.label = readStr(root, "label", patch.label);
  patch.genre = readStr(root, "genre", patch.genre);
  patch.role = readStr(root, "role", patch.role);
  {
    constexpr double kUInt64Limit = 18446744073709551616.0;  // 2^64
    const double rawSeed = readNum(root, "seed", static_cast<double>(patch.seed));
    if (std::isfinite(rawSeed) && rawSeed >= 0.0 && rawSeed < kUInt64Limit) {
      patch.seed = static_cast<uint64_t>(rawSeed);  // checked finite and in range
    } else {
      patch.seed = 0;
    }
  }
  patch.bpm = readNum(root, "bpm", patch.bpm);

  if (const Json* k = root.find("kick")) {
    KickParams& p = patch.kick;
    p.enabled = readBool(*k, "enabled", p.enabled);
    p.tune = readNum(*k, "tune", p.tune);
    p.pitch_amount = readNum(*k, "pitch_amount", p.pitch_amount);
    p.pitch_time = readNum(*k, "pitch_time", p.pitch_time);
    p.decay = readNum(*k, "decay", p.decay);
    p.knock = readNum(*k, "knock", p.knock);
    p.click = readNum(*k, "click", p.click);
    p.click_tone = readNum(*k, "click_tone", p.click_tone);
    p.sub = readNum(*k, "sub", p.sub);
    p.drive = readNum(*k, "drive", p.drive);
    p.punch = readNum(*k, "punch", p.punch);
    p.gain_db = readNum(*k, "gain_db", p.gain_db);
    p.pan = readNum(*k, "pan", p.pan);
  }

  if (const Json* s = root.find("snare")) {
    SnareParams& p = patch.snare;
    p.enabled = readBool(*s, "enabled", p.enabled);
    p.tone = readNum(*s, "tone", p.tone);
    p.tone_decay = readNum(*s, "tone_decay", p.tone_decay);
    p.noise = readNum(*s, "noise", p.noise);
    p.noise_decay = readNum(*s, "noise_decay", p.noise_decay);
    p.noise_tone = readNum(*s, "noise_tone", p.noise_tone);
    p.noise_q = readNum(*s, "noise_q", p.noise_q);
    p.snap = readNum(*s, "snap", p.snap);
    p.drive = readNum(*s, "drive", p.drive);
    p.gain_db = readNum(*s, "gain_db", p.gain_db);
    p.pan = readNum(*s, "pan", p.pan);
  }

  if (const Json* c = root.find("clap")) {
    ClapParams& p = patch.clap;
    p.enabled = readBool(*c, "enabled", p.enabled);
    p.bursts = readIntClamped(*c, "bursts", p.bursts, 1, 6);
    p.spread_ms = readNum(*c, "spread_ms", p.spread_ms);
    p.decay = readNum(*c, "decay", p.decay);
    p.tone = readNum(*c, "tone", p.tone);
    p.q = readNum(*c, "q", p.q);
    p.drive = readNum(*c, "drive", p.drive);
    p.gain_db = readNum(*c, "gain_db", p.gain_db);
    p.pan = readNum(*c, "pan", p.pan);
  }

  if (const Json* h = root.find("hat")) {
    HatParams& p = patch.hat;
    p.enabled = readBool(*h, "enabled", p.enabled);
    p.fm = readBool(*h, "fm", p.fm);
    p.decay = readNum(*h, "decay", p.decay);
    p.hpf = readNum(*h, "hpf", p.hpf);
    p.drive = readNum(*h, "drive", p.drive);
    p.gain_db = readNum(*h, "gain_db", p.gain_db);
    p.pan = readNum(*h, "pan", p.pan);
  }

  if (const Json* h = root.find("hat_open")) {
    HatParams& p = patch.hat_open;
    p.enabled = readBool(*h, "enabled", p.enabled);
    p.fm = readBool(*h, "fm", p.fm);
    p.decay = readNum(*h, "decay", p.decay);
    p.hpf = readNum(*h, "hpf", p.hpf);
    p.drive = readNum(*h, "drive", p.drive);
    p.gain_db = readNum(*h, "gain_db", p.gain_db);
    p.pan = readNum(*h, "pan", p.pan);
  }

  if (const Json* t = root.find("tom")) {
    TomParams& p = patch.tom;
    p.enabled = readBool(*t, "enabled", p.enabled);
    p.tune = readNum(*t, "tune", p.tune);
    p.pitch_amount = readNum(*t, "pitch_amount", p.pitch_amount);
    p.pitch_time = readNum(*t, "pitch_time", p.pitch_time);
    p.decay = readNum(*t, "decay", p.decay);
    p.noise = readNum(*t, "noise", p.noise);
    p.drive = readNum(*t, "drive", p.drive);
    p.gain_db = readNum(*t, "gain_db", p.gain_db);
    p.pan = readNum(*t, "pan", p.pan);
  }

  if (const Json* b = root.find("bus")) {
    patch.bus.drive = readNum(*b, "drive", patch.bus.drive);
    patch.bus.ceiling_db = readNum(*b, "ceiling_db", patch.bus.ceiling_db);
    patch.bus.level_db = readNum(*b, "level_db", patch.bus.level_db);
  }

  if (const Json* p = root.find("pattern")) {
    Pattern& pattern = patch.pattern;
    pattern.bars = readIntClamped(*p, "bars", pattern.bars, 1, 8);
    pattern.swing = readNum(*p, "swing", pattern.swing);
    pattern.humanize = readNum(*p, "humanize", pattern.humanize);
    readSteps(*p, "kick", pattern.kick);
    readSteps(*p, "snare", pattern.snare);
    readSteps(*p, "clap", pattern.clap);
    readSteps(*p, "hat", pattern.hat);
    readSteps(*p, "hat_open", pattern.hat_open);
    readSteps(*p, "tom", pattern.tom);
  }

  if (const Json* mix = root.find("mix"); mix && mix->isObject()) {
    for (const auto& member : mix->obj()) {
      VoiceId voice = VoiceId::Kick;
      if (!parse_voice(member.first, &voice)) continue;
      const Json& voiceJson = member.second;
      if (!voiceJson.isObject()) continue;
      VoiceMix& m = patch.layers[static_cast<std::size_t>(voice)];
      m.synth_db = readNum(voiceJson, "synth_db", m.synth_db);
      const Json* samples = voiceJson.find("samples");
      if (!samples || !samples->isArray()) continue;
      for (const Json& s : samples->arr()) {
        if (!s.isObject()) continue;
        SampleLayer layer;
        layer.path = readStr(s, "path", "");
        if (layer.path.empty()) continue;
        layer.enabled = readBool(s, "enabled", layer.enabled);
        layer.gain_db = readNum(s, "gain_db", layer.gain_db);
        layer.pitch = readNum(s, "pitch", layer.pitch);
        layer.offset_ms = readNum(s, "offset_ms", layer.offset_ms);
        layer.end_ms = readNum(s, "end_ms", layer.end_ms);
        layer.stretch = readNum(s, "stretch", layer.stretch);
        layer.delay_ms = readNum(s, "delay_ms", layer.delay_ms);
        layer.decay = readNum(s, "decay", layer.decay);
        layer.tone = readNum(s, "tone", layer.tone);
        layer.drive = readNum(s, "drive", layer.drive);
        layer.transient = readNum(s, "transient", layer.transient);
        layer.reverse = readBool(s, "reverse", layer.reverse);
        m.samples.push_back(layer);
      }
    }
  }

  patch.sanitize();
  return patch;
}

void Patch::sanitize() {
  if (role != "kit" && role != "oneshot") role = "oneshot";
  if (genre.empty()) genre = "edm";
  if (name.empty()) name = "init";
  if (label.empty()) label = name;

  bpm = clampd(bpm, 40.0, 260.0);
  seed &= 0x7fffffffULL;

  kick.tune = clampd(kick.tune, 22.0, 180.0);
  kick.pitch_amount = clampd(kick.pitch_amount, 0.0, 8.0);
  kick.pitch_time = clampd(kick.pitch_time, 0.003, 0.4);
  kick.decay = clampd(kick.decay, 0.03, 4.0);
  kick.knock = clampd(kick.knock, 0.0, 1.0);
  kick.click = clampd(kick.click, 0.0, 1.0);
  kick.click_tone = clampd(kick.click_tone, 300.0, 12000.0);
  kick.sub = clampd(kick.sub, 0.0, 1.0);
  kick.drive = clampd(kick.drive, 0.0, 1.0);
  kick.punch = clampd(kick.punch, 0.0, 1.0);
  kick.gain_db = clampd(kick.gain_db, -36.0, 12.0);
  kick.pan = clampd(kick.pan, -1.0, 1.0);

  snare.tone = clampd(snare.tone, 80.0, 500.0);
  snare.tone_decay = clampd(snare.tone_decay, 0.03, 1.5);
  snare.noise = clampd(snare.noise, 0.0, 1.0);
  snare.noise_decay = clampd(snare.noise_decay, 0.03, 2.0);
  snare.noise_tone = clampd(snare.noise_tone, 400.0, 14000.0);
  snare.noise_q = clampd(snare.noise_q, 0.3, 6.0);
  snare.snap = clampd(snare.snap, 0.0, 1.0);
  snare.drive = clampd(snare.drive, 0.0, 1.0);
  snare.gain_db = clampd(snare.gain_db, -36.0, 12.0);
  snare.pan = clampd(snare.pan, -1.0, 1.0);

  clap.bursts = std::clamp(clap.bursts, 1, 6);
  clap.spread_ms = clampd(clap.spread_ms, 2.0, 40.0);
  clap.decay = clampd(clap.decay, 0.03, 2.0);
  clap.tone = clampd(clap.tone, 400.0, 8000.0);
  clap.q = clampd(clap.q, 0.3, 5.0);
  clap.drive = clampd(clap.drive, 0.0, 1.0);
  clap.gain_db = clampd(clap.gain_db, -36.0, 12.0);
  clap.pan = clampd(clap.pan, -1.0, 1.0);

  hat.decay = clampd(hat.decay, 0.01, 2.5);
  hat.hpf = clampd(hat.hpf, 1000.0, 16000.0);
  hat.drive = clampd(hat.drive, 0.0, 1.0);
  hat.gain_db = clampd(hat.gain_db, -60.0, 12.0);
  hat.pan = clampd(hat.pan, -1.0, 1.0);

  hat_open.decay = clampd(hat_open.decay, 0.02, 3.0);
  hat_open.hpf = clampd(hat_open.hpf, 1000.0, 16000.0);
  hat_open.drive = clampd(hat_open.drive, 0.0, 1.0);
  hat_open.gain_db = clampd(hat_open.gain_db, -60.0, 12.0);
  hat_open.pan = clampd(hat_open.pan, -1.0, 1.0);

  tom.tune = clampd(tom.tune, 45.0, 600.0);
  tom.pitch_amount = clampd(tom.pitch_amount, 0.0, 4.0);
  tom.pitch_time = clampd(tom.pitch_time, 0.004, 0.3);
  tom.decay = clampd(tom.decay, 0.03, 3.0);
  tom.noise = clampd(tom.noise, 0.0, 1.0);
  tom.drive = clampd(tom.drive, 0.0, 1.0);
  tom.gain_db = clampd(tom.gain_db, -36.0, 12.0);
  tom.pan = clampd(tom.pan, -1.0, 1.0);

  bus.drive = clampd(bus.drive, 0.0, 1.0);
  bus.ceiling_db = clampd(bus.ceiling_db, -24.0, 0.0);
  bus.level_db = clampd(bus.level_db, -36.0, 12.0);

  for (VoiceMix& m : layers) {
    m.synth_db = clampd(m.synth_db, -60.0, 12.0);
    // Empty-path placeholders have no meaning and would not survive the JSON
    // roundtrip; drop them so to_json/from_json stay symmetric.
    m.samples.erase(std::remove_if(m.samples.begin(), m.samples.end(),
                                   [](const SampleLayer& s) { return s.path.empty(); }),
                    m.samples.end());
    if (m.samples.size() > static_cast<std::size_t>(kMaxSampleLayers)) {
      m.samples.resize(kMaxSampleLayers);
    }
    for (SampleLayer& s : m.samples) {
      if (s.path.size() > 1024) s.path.resize(1024);
      s.gain_db = clampd(s.gain_db, -60.0, 12.0);
      s.pitch = clampd(s.pitch, -24.0, 24.0);
      s.offset_ms = clampd(s.offset_ms, 0.0, 10000.0);
      s.end_ms = clampd(s.end_ms, 0.0, 10000.0);
      s.stretch = clampd(s.stretch, 0.25, 4.0);
      s.delay_ms = clampd(s.delay_ms, 0.0, 500.0);
      s.decay = clampd(s.decay, 0.0, 8.0);
      s.tone = clampd(s.tone, -1.0, 1.0);
      s.drive = clampd(s.drive, 0.0, 1.0);
      s.transient = clampd(s.transient, 0.0, 1.0);
    }
  }

  pattern.bars = std::clamp(pattern.bars, 1, 8);
  pattern.swing = clampd(pattern.swing, 0.0, 0.6);
  pattern.humanize = clampd(pattern.humanize, 0.0, 0.4);
}

void Patch::set_voice_enabled(VoiceId voice, bool enabled) {
  switch (voice) {
    case VoiceId::Kick: kick.enabled = enabled; break;
    case VoiceId::Snare: snare.enabled = enabled; break;
    case VoiceId::Clap: clap.enabled = enabled; break;
    case VoiceId::Hat: hat.enabled = enabled; break;
    case VoiceId::HatOpen: hat_open.enabled = enabled; break;
    case VoiceId::Tom: tom.enabled = enabled; break;
  }
}

void Patch::set_voice_gain_db(VoiceId voice, double db) {
  switch (voice) {
    case VoiceId::Kick: kick.gain_db = db; break;
    case VoiceId::Snare: snare.gain_db = db; break;
    case VoiceId::Clap: clap.gain_db = db; break;
    case VoiceId::Hat: hat.gain_db = db; break;
    case VoiceId::HatOpen: hat_open.gain_db = db; break;
    case VoiceId::Tom: tom.gain_db = db; break;
  }
}

bool Patch::has_voice(VoiceId voice) const {
  switch (voice) {
    case VoiceId::Kick: return kick.enabled;
    case VoiceId::Snare: return snare.enabled;
    case VoiceId::Clap: return clap.enabled;
    case VoiceId::Hat: return hat.enabled;
    case VoiceId::HatOpen: return hat_open.enabled;
    case VoiceId::Tom: return tom.enabled;
  }
  return false;
}

VoiceId Patch::primary_voice() const {
  for (int i = 0; i < kNumVoices; ++i) {
    const auto v = static_cast<VoiceId>(i);
    if (has_voice(v)) return v;
  }
  return VoiceId::Kick;
}

bool Patch::anyEnabled() const {
  for (int i = 0; i < kNumVoices; ++i) {
    if (has_voice(static_cast<VoiceId>(i))) return true;
  }
  return false;
}

}  // namespace drum
