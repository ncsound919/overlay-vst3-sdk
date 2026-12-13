#include "mpc3000/parameters.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace mpc3000 {
namespace {

double clamp01(double v) {
  // NaN fails every comparison, so reject it explicitly; otherwise it would
  // poison stored values and every downstream float->int conversion.
  if (!std::isfinite(v)) return 0.0;
  return v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v;
}

double denormalise(const ParamSpec& spec, double n) {
  n = clamp01(n);
  if (spec.log) {
    const double min = std::max(spec.min, 1e-6);
    return min * std::pow(spec.max / min, n);
  }
  return spec.min + n * (spec.max - spec.min);
}

double normalise(const ParamSpec& spec, double real) {
  if (spec.log) {
    const double min = std::max(spec.min, 1e-6);
    return clamp01(std::log(std::max(real, min) / min) / std::log(spec.max / min));
  }
  const double span = spec.max - spec.min;
  return std::abs(span) <= 1e-12 ? 0.0 : clamp01((real - spec.min) / span);
}

struct PadDef {
  const char* key;
  const char* label;
  const char* unit;
  double min;
  double max;
  double def;
  double step;
  int decimals;
  bool bipolar;
  bool log;
};

const PadDef kPadDefs[] = {
    {"level", "Level", "dB", -60, 6, 0, 0.1, 1, false, false},
    {"pan", "Pan", "", -50, 50, 0, 1, 0, true, false},
    {"tune", "Tune", "st", -24, 24, 0, 0.01, 2, true, false},
    {"decay", "Decay", "ms", 0, 2000, 2000, 1, 0, false, true},
    {"cutoff", "Cutoff", "Hz", 20, 18000, 18000, 1, 0, false, true},
    {"reso", "Reso", "%", 0, 100, 0, 0.5, 0, false, false},
    {"send", "Delay", "%", 0, 100, 0, 0.5, 0, false, false},
};

const PadDef kMixerStripDefs[] = {
    {"gain", "Gain", "dB", -60, 12, 0, 0.1, 1, false, false},
    {"pan", "Pan", "", -100, 100, 0, 1, 0, true, false},
    {"hpf", "HPF", "Hz", 20, 400, 20, 1, 0, false, true},
    {"loGain", "Lo Gain", "dB", -16, 16, 0, 0.1, 1, true, false},
    {"loFreq", "Lo Freq", "Hz", 35, 220, 60, 1, 0, false, true},
    {"lmGain", "LM Gain", "dB", -16, 16, 0, 0.1, 1, true, false},
    {"lmFreq", "LM Freq", "Hz", 120, 2000, 360, 1, 0, false, true},
    {"hmGain", "HM Gain", "dB", -16, 16, 0, 0.1, 1, true, false},
    {"hmFreq", "HM Freq", "Hz", 800, 8000, 3600, 1, 0, false, true},
    {"hiGain", "Hi Gain", "dB", -16, 16, 0, 0.1, 1, true, false},
    {"hiFreq", "Hi Freq", "Hz", 3500, 16000, 10000, 1, 0, false, true},
    {"drive", "Drive", "%", 0, 100, 0, 0.5, 0, false, false},
    {"compThr", "Comp Thr", "dB", -40, 0, -18, 0.1, 1, false, false},
    {"compRatio", "Ratio", ":1", 1, 10, 2, 0.1, 1, false, false},
};

const char* kMixerStripIds[] = {"ch-1", "ch-2", "ch-3", "ch-4", "ch-5", "ch-6", "ch-7", "ch-8", "master"};

} // namespace

ParameterStore::ParameterStore() {
  add({"master.gain", "Output", "master", "dB", -24, 12, 0, 0.1, 1, false, false});
  add({"master.mix", "Dry / Wet", "master", "%", 0, 100, 100, 0.5, 0, false, false});
  add({"master.character", "Character", "master", "", 0, 2, 0, 1, 0, false, false});
  add({"filter.mode", "Filter Mode", "filter", "", 0, 1, 0, 1, 0, false, false});
  add({"program.transpose", "Transpose", "program", "st", -24, 24, 0, 1, 0, true, false});
  add({"program.tune", "Tune", "program", "ct", -100, 100, 0, 1, 0, true, false});
  add({"seq.swing", "Swing", "seq", "%", 50, 75, 50, 0.5, 1, false, false});
  add({"seq.strength", "Strength", "seq", "%", 0, 100, 100, 0.5, 0, false, false});
  add({"fx.comp.threshold", "Comp Thr", "fx.comp", "dB", -40, 0, -12, 0.1, 1, false, false});
  add({"fx.sat.drive", "Drive", "fx.sat", "%", 0, 100, 20, 0.5, 0, false, false});
  add({"fx.eq.low", "Low", "fx.eq", "dB", -12, 12, 0, 0.1, 1, true, false});
  add({"fx.eq.mid", "Mid", "fx.eq", "dB", -12, 12, 0, 0.1, 1, true, false});
  add({"fx.eq.high", "High", "fx.eq", "dB", -12, 12, 0, 0.1, 1, true, false});
  add({"fx.delay.time", "Time", "fx.delay", "ms", 0, 1000, 250, 1, 0, false, false});
  add({"fx.delay.feedback", "Feedback", "fx.delay", "%", 0, 95, 30, 0.5, 0, false, false});
  add({"fx.delay.mix", "Mix", "fx.delay", "%", 0, 100, 15, 0.5, 0, false, false});
  // ---- saturation ----
  add({"fx.sat.tone", "Tone", "fx.sat", "%", 0, 100, 50, 0.5, 0, false, false});
  add({"fx.sat.mix", "Mix", "fx.sat", "%", 0, 100, 100, 0.5, 0, false, false});
  // ---- compressor ----
  add({"fx.comp.ratio", "Ratio", "fx.comp", ":1", 1, 20, 4, 0.1, 1, false, false});
  add({"fx.comp.attack", "Attack", "fx.comp", "ms", 0.1, 100, 10, 0.1, 1, false, true});
  add({"fx.comp.release", "Release", "fx.comp", "ms", 10, 1000, 150, 1, 0, false, true});
  // ---- delay ----
  add({"fx.delay.width", "Width", "fx.delay", "%", 0, 100, 100, 0.5, 0, false, false});
  // ---- limiter ----
  add({"fx.limiter.ceiling", "Ceiling", "fx.limiter", "dB", -12, 0, -0.3, 0.1, 1, false, false});
  add({"fx.limiter.release", "Release", "fx.limiter", "ms", 10, 500, 100, 1, 0, false, true});
  // ---- chorus ----
  add({"fx.chorus.rate", "Rate", "fx.chorus", "Hz", 0.05, 5, 0.8, 0.01, 2, false, true});
  add({"fx.chorus.depth", "Depth", "fx.chorus", "%", 0, 100, 45, 0.5, 0, false, false});
  add({"fx.chorus.mix", "Mix", "fx.chorus", "%", 0, 100, 35, 0.5, 0, false, false});
  // ---- phaser ----
  add({"fx.phaser.rate", "Rate", "fx.phaser", "Hz", 0.05, 5, 0.5, 0.01, 2, false, true});
  add({"fx.phaser.depth", "Depth", "fx.phaser", "%", 0, 100, 60, 0.5, 0, false, false});
  add({"fx.phaser.feedback", "Feedback", "fx.phaser", "%", 0, 95, 40, 0.5, 0, false, false});
  // ---- reverb ----
  add({"fx.reverb.size", "Size", "fx.reverb", "%", 0, 100, 55, 0.5, 0, false, false});
  add({"fx.reverb.decay", "Decay", "fx.reverb", "s", 0.2, 10, 2.5, 0.01, 2, false, true});
  add({"fx.reverb.mix", "Mix", "fx.reverb", "%", 0, 100, 25, 0.5, 0, false, false});
  // ---- filter ----
  add({"fx.filter.cutoff", "Cutoff", "fx.filter", "Hz", 20, 18000, 2000, 1, 0, false, true});
  add({"fx.filter.reso", "Reso", "fx.filter", "%", 0, 100, 20, 0.5, 0, false, false});
  // ---- crush ----
  add({"fx.crush.bits", "Bits", "fx.crush", "bit", 4, 16, 16, 0.1, 1, false, false});
  add({"fx.crush.rate", "Downsample", "fx.crush", "x", 1, 32, 1, 1, 0, false, false});
  add({"fx.crush.mix", "Mix", "fx.crush", "%", 0, 100, 100, 0.5, 0, false, false});
  // ---- output stage (MPC3000 analog chain) ----
  add({"outstage.drive", "Drive", "outstage", "%", 0, 100, 20, 0.5, 0, false, false});
  add({"outstage.reconFc", "Recon FC", "outstage", "Hz", 10000, 40000, 26000, 100, 0, false, false});
  add({"outstage.deemphasis", "De-emphasis", "outstage", "", 0, 1, 0, 1, 0, false, false});
  add({"outstage.noise", "Noise", "outstage", "%", 0, 100, 0, 0.5, 0, false, false});
  add({"outstage.crosstalk", "Crosstalk", "outstage", "%", 0, 100, 0, 0.5, 0, false, false});
  add({"outstage.osFactor", "OS Factor", "outstage", "x", 0, 8, 0, 4, 0, false, false});

  for (int pad = 0; pad < 128; pad++) {
    const char bank = "ABCDEFGH"[pad / 16];
    std::ostringstream label;
    label << bank << (pad % 16 + 1 < 10 ? "0" : "") << (pad % 16 + 1);
    for (const auto& def : kPadDefs) {
      ParamSpec spec;
      spec.id = "pad." + std::to_string(pad) + "." + def.key;
      spec.label = label.str() + " " + def.label;
      spec.group = "pad";
      spec.unit = def.unit;
      spec.min = def.min;
      spec.max = def.max;
      spec.def = def.def;
      spec.step = def.step;
      spec.decimals = def.decimals;
      spec.bipolar = def.bipolar;
      spec.log = def.log;
      add(spec);
    }
  }

  for (int i = 0; i < 9; ++i) {
    const std::string stripId = kMixerStripIds[i];
    const std::string labelPrefix = stripId == "master" ? "Master" : "Ch " + std::to_string(i + 1);
    for (const auto& def : kMixerStripDefs) {
      ParamSpec spec;
      spec.id = "mix." + stripId + "." + def.key;
      spec.label = labelPrefix + " " + def.label;
      spec.group = stripId == "master" ? "mix.master" : "mix.ch";
      spec.unit = def.unit;
      spec.min = def.min;
      spec.max = def.max;
      spec.def = def.def;
      spec.step = def.step;
      spec.decimals = def.decimals;
      spec.bipolar = def.bipolar;
      spec.log = def.log;
      add(spec);
    }
  }
}

void ParameterStore::add(const ParamSpec& spec) {
  m_index[spec.id] = m_specs.size();
  m_specs.push_back(spec);
  m_values.push_back(normalise(spec, spec.def));
}

const ParamSpec* ParameterStore::find(const std::string& id) const {
  const auto it = m_index.find(id);
  return it == m_index.end() ? nullptr : &m_specs[it->second];
}

double ParameterStore::getNormalized(const std::string& id) const {
  const auto it = m_index.find(id);
  return it == m_index.end() ? 0.0 : m_values[it->second];
}

double ParameterStore::getReal(const std::string& id) const {
  const auto it = m_index.find(id);
  if (it == m_index.end()) return 0.0;
  return denormalise(m_specs[it->second], m_values[it->second]);
}

void ParameterStore::setNormalized(const std::string& id, double value) {
  const auto it = m_index.find(id);
  if (it == m_index.end()) return;
  const double next = clamp01(value);
  if (m_values[it->second] == next) return;
  m_values[it->second] = next;
  bumpRevision();
}

void ParameterStore::setReal(const std::string& id, double value) {
  const auto it = m_index.find(id);
  if (it == m_index.end()) return;
  const double next = normalise(m_specs[it->second], value);
  if (m_values[it->second] == next) return;
  m_values[it->second] = next;
  bumpRevision();
}

std::string ParameterStore::format(const std::string& id) const {
  const ParamSpec* spec = find(id);
  if (!spec) return "-";
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.*f", spec->decimals, getReal(id));
  std::string out(buf);
  if (!spec->unit.empty()) out += " " + spec->unit;
  return out;
}

} // namespace mpc3000
