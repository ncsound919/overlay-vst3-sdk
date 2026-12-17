#include "drum/presets.h"

#include <algorithm>
#include <array>
#include <string>

namespace drum {
namespace {

using Steps = std::array<uint8_t, 16>;

Steps steps(const char* text) {
  Steps out{};
  for (std::size_t i = 0; i < out.size() && text[i] != '\0'; ++i) {
    out[i] = (text[i] == 'x' || text[i] == 'X' || text[i] == '1') ? 1 : 0;
  }
  return out;
}

Pattern pattern(int bars, double swing, double humanize, const char* kick, const char* snare,
                const char* clap, const char* hat, const char* hatOpen, const char* tom) {
  Pattern p;
  p.bars = bars;
  p.swing = swing;
  p.humanize = humanize;
  p.kick = steps(kick);
  p.snare = steps(snare);
  p.clap = steps(clap);
  p.hat = steps(hat);
  p.hat_open = steps(hatOpen);
  p.tom = steps(tom);
  return p;
}

Patch shell(const char* name, const char* label, const char* genre, uint64_t seed) {
  Patch p;
  p.name = name;
  p.label = label;
  p.genre = genre;
  p.role = "oneshot";
  p.seed = seed;
  p.kick.enabled = false;  // each preset opts its voice in
  return p;
}

std::vector<Patch> buildFactory() {
  std::vector<Patch> v;

  // ---------------------------------------------------------------- kicks
  {
    Patch p = shell("edm_kick", "EDM Kick", "edm", 1101);
    p.kick.enabled = true;
    p.kick.tune = 50.0;
    p.kick.pitch_amount = 2.6;
    p.kick.pitch_time = 0.022;
    p.kick.decay = 0.32;
    p.kick.knock = 0.35;
    p.kick.click = 0.45;
    p.kick.click_tone = 3800.0;
    p.kick.sub = 0.25;
    p.kick.drive = 0.5;
    p.kick.punch = 0.55;
    p.bus.drive = 0.18;
    v.push_back(p);
  }
  {
    // "808" is a trademark; DRUM_PLAN.md's own rule allows the
    // "808-style" descriptive workaround, so the preset is named for its role.
    Patch p = shell("trap_sub", "Trap Sub (808-style)", "trap", 1102);
    p.kick.enabled = true;
    p.kick.tune = 41.2;
    p.kick.pitch_amount = 2.9;
    p.kick.pitch_time = 0.018;
    p.kick.decay = 1.6;
    p.kick.knock = 0.08;
    p.kick.click = 0.1;
    p.kick.click_tone = 2600.0;
    p.kick.sub = 0.0;
    p.kick.drive = 0.35;
    p.kick.punch = 0.2;
    p.bus.drive = 0.1;
    v.push_back(p);
  }
  {
    Patch p = shell("boombap_kick", "Boom Bap Kick", "boombap", 1103);
    p.kick.enabled = true;
    p.kick.tune = 58.0;
    p.kick.pitch_amount = 1.8;
    p.kick.pitch_time = 0.035;
    p.kick.decay = 0.3;
    p.kick.knock = 0.3;
    p.kick.click = 0.28;
    p.kick.click_tone = 2100.0;
    p.kick.sub = 0.05;
    p.kick.drive = 0.6;
    p.kick.punch = 0.3;
    p.bus.drive = 0.24;
    v.push_back(p);
  }
  {
    Patch p = shell("techno_kick", "Techno Kick", "edm", 1104);
    p.kick.enabled = true;
    p.kick.tune = 47.0;
    p.kick.pitch_amount = 3.8;
    p.kick.pitch_time = 0.011;
    p.kick.decay = 0.45;
    p.kick.knock = 0.45;
    p.kick.click = 0.5;
    p.kick.click_tone = 5200.0;
    p.kick.sub = 0.2;
    p.kick.drive = 0.7;
    p.kick.punch = 0.7;
    p.bus.drive = 0.2;
    v.push_back(p);
  }

  // --------------------------------------------------------------- snares
  {
    Patch p = shell("edm_snare", "EDM Snare", "edm", 1201);
    p.snare.enabled = true;
    p.snare.tone = 195.0;
    p.snare.tone_decay = 0.11;
    p.snare.noise = 0.72;
    p.snare.noise_decay = 0.16;
    p.snare.noise_tone = 4500.0;
    p.snare.noise_q = 0.9;
    p.snare.snap = 0.5;
    p.snare.drive = 0.4;
    v.push_back(p);
  }
  {
    Patch p = shell("boombap_snare", "Boom Bap Snare", "boombap", 1202);
    p.snare.enabled = true;
    p.snare.tone = 176.0;
    p.snare.tone_decay = 0.2;
    p.snare.noise = 0.7;
    p.snare.noise_decay = 0.24;
    p.snare.noise_tone = 2400.0;
    p.snare.noise_q = 0.8;
    p.snare.snap = 0.45;
    p.snare.drive = 0.55;
    p.snare.gain_db = -2.0;
    v.push_back(p);
  }
  {
    Patch p = shell("trap_snare", "Trap Snare", "trap", 1203);
    p.snare.enabled = true;
    p.snare.tone = 210.0;
    p.snare.tone_decay = 0.09;
    p.snare.noise = 0.85;
    p.snare.noise_decay = 0.13;
    p.snare.noise_tone = 6000.0;
    p.snare.noise_q = 0.7;
    p.snare.snap = 0.65;
    p.snare.drive = 0.3;
    p.snare.gain_db = -2.5;
    v.push_back(p);
  }

  // ---------------------------------------------------------------- claps
  {
    Patch p = shell("edm_clap", "EDM Clap", "edm", 1301);
    p.clap.enabled = true;
    p.clap.bursts = 4;
    p.clap.spread_ms = 8.5;
    p.clap.decay = 0.32;
    p.clap.tone = 1300.0;
    p.clap.q = 0.9;
    p.clap.drive = 0.4;
    v.push_back(p);
  }
  {
    Patch p = shell("boombap_clap", "Boom Bap Clap", "boombap", 1302);
    p.clap.enabled = true;
    p.clap.bursts = 3;
    p.clap.spread_ms = 12.0;
    p.clap.decay = 0.26;
    p.clap.tone = 1000.0;
    p.clap.q = 1.0;
    p.clap.drive = 0.5;
    p.clap.pan = -0.05;
    v.push_back(p);
  }
  {
    Patch p = shell("trap_clap", "Trap Clap", "trap", 1303);
    p.clap.enabled = true;
    p.clap.bursts = 4;
    p.clap.spread_ms = 9.5;
    p.clap.decay = 0.38;
    p.clap.tone = 1500.0;
    p.clap.q = 0.8;
    p.clap.drive = 0.3;
    p.clap.pan = -0.1;
    v.push_back(p);
  }

  // ----------------------------------------------------------------- hats
  {
    Patch p = shell("hat_closed", "Closed Hat", "edm", 1401);
    p.hat.enabled = true;
    p.hat.fm = false;
    p.hat.decay = 0.055;
    p.hat.hpf = 8000.0;
    p.hat.drive = 0.2;
    p.hat.gain_db = -10.0;
    p.hat.pan = 0.18;
    v.push_back(p);
  }
  {
    Patch p = shell("hat_open", "Open Hat", "edm", 1402);
    p.hat_open.enabled = true;
    p.hat_open.fm = false;
    p.hat_open.decay = 0.5;
    p.hat_open.hpf = 7000.0;
    p.hat_open.drive = 0.18;
    p.hat_open.gain_db = -12.0;
    p.hat_open.pan = 0.18;
    v.push_back(p);
  }
  {
    Patch p = shell("hat_trap", "Trap Hat", "trap", 1403);
    p.hat.enabled = true;
    p.hat.fm = false;
    p.hat.decay = 0.035;
    p.hat.hpf = 10000.0;
    p.hat.drive = 0.3;
    p.hat.gain_db = -11.0;
    p.hat.pan = 0.22;
    v.push_back(p);
  }
  {
    Patch p = shell("hat_fm", "FM Hat", "edm", 1404);
    p.hat.enabled = true;
    p.hat.fm = true;
    p.hat.decay = 0.09;
    p.hat.hpf = 8000.0;
    p.hat.drive = 0.25;
    p.hat.gain_db = -10.0;
    p.hat.pan = 0.15;
    v.push_back(p);
  }

  // ----------------------------------------------------------------- toms
  {
    Patch p = shell("tom_floor", "Floor Tom", "boombap", 1501);
    p.tom.enabled = true;
    p.tom.tune = 98.0;
    p.tom.pitch_amount = 0.7;
    p.tom.pitch_time = 0.045;
    p.tom.decay = 0.45;
    p.tom.noise = 0.08;
    p.tom.drive = 0.2;
    p.tom.pan = -0.25;
    v.push_back(p);
  }
  {
    Patch p = shell("tom_rack", "Rack Tom", "boombap", 1502);
    p.tom.enabled = true;
    p.tom.tune = 172.0;
    p.tom.pitch_amount = 0.8;
    p.tom.pitch_time = 0.035;
    p.tom.decay = 0.3;
    p.tom.noise = 0.06;
    p.tom.drive = 0.18;
    p.tom.gain_db = -4.0;
    p.tom.pan = 0.25;
    v.push_back(p);
  }

  // ----------------------------------------------------------------- kits
  auto byName = [&](const char* name) -> const Patch& {
    for (const Patch& p : v) {
      if (p.name == name) return p;
    }
    return v.front();
  };

  {
    Patch p = shell("edm_kit", "EDM Kit", "edm", 2101);
    p.role = "kit";
    p.bpm = 128.0;
    p.kick = byName("edm_kick").kick;
    p.clap = byName("edm_clap").clap;
    p.hat_open = byName("hat_open").hat_open;
    p.hat = byName("hat_closed").hat;
    p.hat.enabled = false;
    p.kick.gain_db = 0.0;
    p.clap.gain_db = -7.0;
    p.hat_open.gain_db = -15.0;
    p.bus.drive = 0.18;
    p.pattern = pattern(4, 0.0, 0.04, "x...x...x...x...", "................", "....x.......x...",
                        "................", "..x...x...x...x.", "................");
    v.push_back(p);
  }
  {
    Patch p = shell("boombap_kit", "Boom Bap Kit", "boombap", 2102);
    p.role = "kit";
    p.bpm = 90.0;
    p.kick = byName("boombap_kick").kick;
    p.snare = byName("boombap_snare").snare;
    p.clap = byName("boombap_clap").clap;
    p.hat = byName("hat_closed").hat;
    p.kick.gain_db = 0.0;
    p.snare.gain_db = -3.0;
    p.clap.gain_db = -9.0;
    p.hat.gain_db = -14.0;
    p.bus.drive = 0.26;
    p.pattern = pattern(4, 0.3, 0.09, "x..x..x...x.....", "....x.......x...", "............x...",
                        "x.x.x.x.x.x.x.x.", "................", "................");
    v.push_back(p);
  }
  {
    Patch p = shell("trap_kit", "Trap Kit", "trap", 2103);
    p.role = "kit";
    p.bpm = 140.0;
    p.kick = byName("trap_sub").kick;
    p.snare = byName("trap_snare").snare;
    p.clap = byName("trap_clap").clap;
    p.hat = byName("hat_trap").hat;
    p.hat_open = byName("hat_open").hat_open;
    p.kick.gain_db = 0.0;
    p.snare.gain_db = -6.0;
    p.clap.gain_db = -8.0;
    p.hat.gain_db = -16.0;
    p.hat_open.gain_db = -18.0;
    p.bus.drive = 0.12;
    p.pattern = pattern(4, 0.0, 0.04, "x.........x.....", "........x.......", "........x.......",
                        "xxxxxxxxxxxxxxxx", "..............x.", "................");
    v.push_back(p);
  }

  for (Patch& p : v) p.sanitize();
  return v;
}

}  // namespace

const std::vector<Patch>& factoryPresets() {
  static const std::vector<Patch> presets = buildFactory();
  return presets;
}

const Patch* findPreset(const std::string& name) {
  for (const Patch& p : factoryPresets()) {
    if (p.name == name) return &p;
  }
  return nullptr;
}

}  // namespace drum
