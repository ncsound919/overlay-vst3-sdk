#include "mpc3000/session_player.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mpc3000 {
namespace {

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Small deterministic PRNG. No random_device/global state, no audio-thread work.
struct Rng {
  uint32_t s = 0x9e3779b9u;
  explicit Rng(uint32_t seed) : s(seed ? seed : 0x9e3779b9u) {}
  uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  double unit() { return double(next() & 0xffffffu) / double(0x1000000u); }
  int range(int n) { return n <= 0 ? 0 : int(next() % uint32_t(n)); }
};

std::vector<int> scaleSteps(const std::string& mode) {
  const std::string m = lower(mode);
  if (m == "minor" || m == "aeolian") return {0, 2, 3, 5, 7, 8, 10};
  if (m == "dorian") return {0, 2, 3, 5, 7, 9, 10};
  if (m == "mixolydian") return {0, 2, 4, 5, 7, 9, 10};
  if (m == "lydian") return {0, 2, 4, 6, 7, 9, 11};
  if (m == "phrygian") return {0, 1, 3, 5, 7, 8, 10};
  if (m == "locrian") return {0, 1, 3, 5, 6, 8, 10};
  if (m == "harmonic_minor") return {0, 2, 3, 5, 7, 8, 11};
  return {0, 2, 4, 5, 7, 9, 11};
}

int floorDiv(int a, int b) {
  const int q = a / b;
  return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

int scalePitchAt(int rootPc, const std::string& mode, int degree, int octave) {
  const auto steps = scaleSteps(mode);
  const int oct = floorDiv(degree, 7);
  const int idx = degree - oct * 7;
  const int interval = steps[size_t((idx % 7 + 7) % 7)];
  return 12 * (octave + oct) + normalizePc(rootPc) + interval;
}

int scaleDegreeOfPc(int pc, int rootPc, const std::string& mode) {
  const auto steps = scaleSteps(mode);
  int best = 0;
  int bestDist = 99;
  for (int i = 0; i < 7; ++i) {
    const int d = std::abs(normalizePc(pc) - normalizePc(rootPc + steps[size_t(i)]));
    if (d < bestDist) { bestDist = d; best = i; }
  }
  return best;
}

int fitRange(int pitch, int lo, int hi) {
  if (hi < lo) std::swap(lo, hi);
  while (pitch < lo) pitch += 12;
  while (pitch > hi) pitch -= 12;
  return std::clamp(pitch, lo, hi);
}

bool nearBeat(double b) { return std::fabs(b - std::round(b)) < 0.06; }

const ProgressionEvent* eventAt(const Progression& p, double beat) {
  for (const auto& e : p.events) {
    if (beat >= e.startBeat - 1e-9 && beat < e.startBeat + e.lengthBeat - 1e-9) return &e;
  }
  return p.events.empty() ? nullptr : &p.events.back();
}

std::vector<int> chordPcsFor(const ProgressionEvent& ev) {
  if (!ev.chord.pitchClasses.empty()) return ev.chord.pitchClasses;
  return chordPitchClasses(ev.chord.rootPc, ev.chord.quality);
}

void pushNote(std::vector<NoteEvent>& out, int pitch, double start, double length, int velocity) {
  NoteEvent n;
  n.id.clear();
  n.pitch = std::clamp(pitch, 0, 127);
  n.startBeat = std::max(0.0, start);
  n.lengthBeat = std::max(0.05, length);
  n.velocity = std::clamp(velocity, 1, 127);
  out.push_back(std::move(n));
}

void makeMonophonic(std::vector<NoteEvent>& notes) {
  std::sort(notes.begin(), notes.end(), [](const NoteEvent& a, const NoteEvent& b) {
    if (a.startBeat != b.startBeat) return a.startBeat < b.startBeat;
    return a.pitch < b.pitch;
  });
  for (size_t i = 0; i + 1 < notes.size(); ++i) {
    const double next = notes[i + 1].startBeat;
    if (notes[i].startBeat + notes[i].lengthBeat > next) {
      notes[i].lengthBeat = std::max(0.05, next - notes[i].startBeat - 0.01);
    }
  }
}

std::vector<int> voicingFor(const std::vector<int>& pcs, int center, int lo, int hi, size_t maxNotes) {
  std::vector<int> v;
  for (int pc : pcs) {
    const int p = nearestChordTone(center, {pc}, lo, hi);
    if (std::find(v.begin(), v.end(), p) == v.end()) v.push_back(p);
  }
  std::sort(v.begin(), v.end());
  if (v.size() > maxNotes) v.resize(maxNotes);
  return v;
}

double medianOf(std::vector<double> v) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

std::vector<double> onsetsOf(const std::vector<NoteEvent>& notes) {
  std::vector<double> ons;
  for (const auto& n : notes) {
    if (ons.empty() || std::fabs(n.startBeat - ons.back()) > 0.06) ons.push_back(n.startBeat);
  }
  std::sort(ons.begin(), ons.end());
  return ons;
}

// ---------------------------------------------------------------------------
// Composer: motif-driven phrase generation. Clean-room cells only.
// ---------------------------------------------------------------------------

std::vector<NoteEvent> composeMelody(const Progression& prog, const PlayStyle& st, int keyRoot,
                                     const std::string& mode, int rmin, int rmax, int baseVel,
                                     double length, int variation, uint32_t seed) {
  Rng rng(seed);
  std::vector<NoteEvent> notes;
  if (prog.events.empty()) return notes;
  const auto& cells = st.motifCells;
  const auto& rhythms = st.rhythmCells;

  for (size_t ei = 0; ei < prog.events.size(); ++ei) {
    const auto& ev = prog.events[ei];
    const int chordDeg = scaleDegreeOfPc(ev.chord.rootPc, keyRoot, mode);
    const auto& cell = cells.empty() ? std::vector<int>{0, 2, 4, 7}
                                     : cells[size_t((ei / 2 + size_t(variation)) % cells.size())];
    const auto& rhythm = rhythms.empty() ? std::vector<double>{0.0, 0.5, 1.0, 1.5}
                                         : rhythms[size_t((ei / 2 + size_t(variation)) % rhythms.size())];
    const size_t n = std::min(cell.size(), rhythm.size());
    double prevOnset = -1.0;

    for (size_t i = 0; i < n; ++i) {
      double off = rhythm[i];
      if (off >= ev.lengthBeat - 1e-9) continue;
      // Space/breath; never drop the downbeat anchor.
      if (st.restProbability > 0.0 && !(i == 0 && nearBeat(off)) && rng.unit() < st.restProbability) continue;

      double onset = ev.startBeat + off;
      // Swing: delay off-beat eighths. Applied deterministically off-RT.
      if (st.swing > 0.5) {
        const double frac = off - std::floor(off);
        if (std::fabs(frac - 0.5) < 0.26) onset += (st.swing - 0.5) * 0.5;
      }
      onset += st.pushPullBeats;
      onset = std::max(0.0, onset);
      if (onset >= length - 1e-9) continue;
      if (onset <= prevOnset + 1e-6) onset = prevOnset + 0.05;

      int deg = chordDeg + cell[i];
      if (variation == 1 && i + 1 == n) deg += 1; // leading/upper-neighbour variant
      int pitch = scalePitchAt(keyRoot, mode, deg, st.registerOctave);
      pitch = fitRange(pitch, rmin, rmax);

      // Strong beats are chord-tone anchors; weak beats may pass through the scale.
      if (nearBeat(onset) || i == 0) pitch = nearestChordTone(pitch, chordPcsFor(ev), rmin, rmax);
      if (variation == 2 && i + 1 == n) pitch = fitRange(pitch - 1, rmin, rmax); // chromatic lower neighbour

      const double nextOff = (i + 1 < n) ? rhythm[i + 1] : ev.lengthBeat;
      double len = std::min(st.noteLengthBeats, std::max(0.12, nextOff - off));
      if (st.idiom.find("funk") != std::string::npos || st.genre == "funk") len = std::min(len, 0.22);

      const bool accent = nearBeat(onset);
      const int vel = baseVel + (accent ? 7 : 0) + int(std::lround((rng.unit() * 2.0 - 1.0) * st.humanization * 6.0));
      pushNote(notes, pitch, onset, len, vel);
      prevOnset = onset;
    }
  }

  // Chromatic leading-tone approach at chord changes (classic forward pull).
  if (st.leadingTone && prog.events.size() > 1) {
    for (size_t ei = 1; ei < prog.events.size(); ++ei) {
      const double b = prog.events[ei].startBeat;
      if (b <= 0.3 || b >= length) continue;
      bool exists = false;
      for (const auto& n : notes) if (std::fabs(n.startBeat - (b - 0.25)) < 0.06) { exists = true; break; }
      if (exists) continue;
      const int targetPc = normalizePc(prog.events[ei].chord.rootPc);
      const int ltPc = normalizePc(targetPc - 1);
      int p = 12 * st.registerOctave + ltPc;
      p = fitRange(p, rmin, rmax);
      if (normalizePc(p) == ltPc) pushNote(notes, p, b - 0.25, 0.2, baseVel + 3);
    }
  }

  makeMonophonic(notes);
  return notes;
}

std::vector<NoteEvent> composeComping(const Progression& prog, const PlayStyle& st, int keyRoot,
                                      const std::string& mode, int rmin, int rmax, int baseVel,
                                      double length, int variation, uint32_t seed) {
  (void)keyRoot; (void)mode;
  Rng rng(seed);
  std::vector<NoteEvent> notes;
  if (prog.events.empty()) return notes;
  int center = (rmin + rmax) / 2;
  for (size_t ei = 0; ei < prog.events.size(); ++ei) {
    const auto& ev = prog.events[ei];
    const auto& rhythm = st.rhythmCells.empty()
        ? std::vector<double>{0.0, 1.5, 2.5}
        : st.rhythmCells[size_t((ei + size_t(variation)) % st.rhythmCells.size())];
    const auto pcs = chordPcsFor(ev);
    for (size_t i = 0; i < rhythm.size(); ++i) {
      const double off = rhythm[i];
      if (off >= ev.lengthBeat - 1e-9) continue;
      double onset = ev.startBeat + off + st.pushPullBeats;
      onset = std::max(0.0, onset);
      if (onset >= length - 1e-9) continue;
      const auto voicing = voicingFor(pcs, center, rmin, rmax, 3);
      if (voicing.empty()) continue;
      const bool accent = nearBeat(onset);
      for (int p : voicing) {
        const int vel = baseVel - 4 + (accent ? 6 : 0) + rng.range(3);
        pushNote(notes, p, onset, st.noteLengthBeats, vel);
      }
      center = (voicing.front() + voicing.back()) / 2;
    }
  }
  // Keep comping polyphonic but avoid exact duplicates at the same onset/pitch.
  std::sort(notes.begin(), notes.end(), [](const NoteEvent& a, const NoteEvent& b) {
    if (a.startBeat != b.startBeat) return a.startBeat < b.startBeat;
    return a.pitch < b.pitch;
  });
  notes.erase(std::unique(notes.begin(), notes.end(), [](const NoteEvent& a, const NoteEvent& b) {
    return std::fabs(a.startBeat - b.startBeat) < 1e-9 && a.pitch == b.pitch;
  }), notes.end());
  return notes;
}

std::vector<NoteEvent> composeBass(const Progression& prog, const PlayStyle& st, int keyRoot,
                                   const std::string& mode, int rmin, int rmax, int baseVel,
                                   double length, int variation, uint32_t seed) {
  (void)mode;
  Rng rng(seed);
  std::vector<NoteEvent> notes;
  if (prog.events.empty()) return notes;
  const bool walking = st.idiom.find("walking") != std::string::npos;
  const bool funk = st.genre == "funk" || st.idiom.find("pocket") != std::string::npos ||
                    st.id.find("funk") != std::string::npos;
  const int lo = std::max(24, rmin);
  const int hi = std::min(72, rmax);

  for (size_t ei = 0; ei < prog.events.size(); ++ei) {
    const auto& ev = prog.events[ei];
    const int root = normalizePc(ev.chord.rootPc);
    const int nextRoot = (ei + 1 < prog.events.size()) ? normalizePc(prog.events[ei + 1].chord.rootPc) : normalizePc(keyRoot);

    if (walking) {
      const int pcs[4] = {root, normalizePc(root + 7), normalizePc(root + ((variation + int(ei)) % 2 ? 3 : 4)),
                          normalizePc(nextRoot - 1)}; // chromatic approach to next root
      for (int b = 0; b < 4 && double(b) < ev.lengthBeat - 1e-9; ++b) {
        const int pc = pcs[b];
        int p = nearestChordTone(36 + pc, {pc}, lo, hi);
        p = fitRange(p, lo, hi);
        const int vel = baseVel + (b == 0 ? 5 : (b == 3 ? 2 : 0));
        pushNote(notes, p, ev.startBeat + b, 0.92, vel);
      }
    } else if (funk) {
      const auto& rhythm = st.rhythmCells.empty() ? std::vector<double>{0.0, 0.75, 1.5, 2.5, 3.0}
                                                  : st.rhythmCells[size_t((ei + size_t(variation)) % st.rhythmCells.size())];
      const auto& cell = st.motifCells.empty() ? std::vector<int>{0, 0, 7, 0, 12}
                                               : st.motifCells[size_t((ei + size_t(variation)) % st.motifCells.size())];
      for (size_t i = 0; i < rhythm.size() && i < cell.size(); ++i) {
        const double off = rhythm[i];
        if (off >= ev.lengthBeat - 1e-9) continue;
        if (st.restProbability > 0.0 && i > 0 && rng.unit() < st.restProbability) continue;
        double onset = ev.startBeat + off + st.pushPullBeats;
        onset = std::max(0.0, onset);
        if (onset >= length - 1e-9) continue;
        const int deg = cell[i];
        int p = 12 * std::max(2, st.registerOctave - 2) + root + deg;
        p = fitRange(p, lo, hi);
        // Anchor on root/fifth at strong onsets; keep octave pops.
        if (nearBeat(onset)) p = nearestChordTone(p, {root}, lo, hi);
        const bool accent = nearBeat(onset);
        const int vel = baseVel + (accent ? 6 : -2) + rng.range(4);
        pushNote(notes, p, onset, 0.2, vel);
      }
    } else {
      // Bossa/groove bass: root/fifth with light syncopation and anticipation.
      const auto& rhythm = st.rhythmCells.empty() ? std::vector<double>{0.0, 2.0, 2.66}
                                                  : st.rhythmCells[size_t((ei + size_t(variation)) % st.rhythmCells.size())];
      for (size_t i = 0; i < rhythm.size(); ++i) {
        const double off = rhythm[i];
        if (off >= ev.lengthBeat - 1e-9) continue;
        double onset = ev.startBeat + off + st.pushPullBeats;
        onset = std::max(0.0, onset);
        if (onset >= length - 1e-9) continue;
        const int pc = (i % 3 == 1) ? normalizePc(root + 7) : root;
        int p = nearestChordTone(36 + pc, {pc}, lo, hi);
        p = fitRange(p, lo, hi);
        pushNote(notes, p, onset, st.noteLengthBeats, baseVel + (i == 0 ? 4 : 0));
      }
      if (st.chromaticApproach && ei + 1 < prog.events.size()) {
        const double b = prog.events[ei + 1].startBeat;
        if (b - 0.25 < length) {
          int p = fitRange(12 * std::max(2, st.registerOctave - 2) + normalizePc(nextRoot - 1), lo, hi);
          if (normalizePc(p) == normalizePc(nextRoot - 1)) pushNote(notes, p, b - 0.25, 0.2, baseVel + 2);
        }
      }
    }
  }
  makeMonophonic(notes);
  return notes;
}

std::vector<NoteEvent> composeNotes(const Progression& prog, const PlayStyle& st, int keyRoot,
                                    const std::string& mode, int rmin, int rmax, int baseVel,
                                    double length, int variation, uint32_t seed, const std::string& role) {
  const std::string r = lower(role.empty() ? st.role : role);
  if (r == "bass" || st.styleArchetype.find("bass") != std::string::npos) {
    return composeBass(prog, st, keyRoot, mode, rmin, rmax, baseVel, length, variation, seed);
  }
  if (r == "comping" || r == "accompaniment" || r == "chords") {
    return composeComping(prog, st, keyRoot, mode, rmin, rmax, baseVel, length, variation, seed);
  }
  return composeMelody(prog, st, keyRoot, mode, rmin, rmax, baseVel, length, variation, seed);
}

// ---------------------------------------------------------------------------
// Deterministic agent team (no LLM, no network): theory critic + producer +
// conductor. Scores are explainable rubrics, not a quality guarantee.
// ---------------------------------------------------------------------------

double scoreTheory(const std::vector<NoteEvent>& notes, const Progression& prog,
                   int keyRoot, const std::string& mode, int rmin, int rmax) {
  if (notes.empty()) return 0.0;
  (void)keyRoot; (void)mode;
  int strong = 0, hits = 0, leading = 0;
  double leapPenalty = 0.0;
  int prev = -1;
  for (size_t i = 0; i < notes.size(); ++i) {
    const auto& n = notes[i];
    const auto* ev = eventAt(prog, n.startBeat);
    if (ev && nearBeat(n.startBeat)) {
      ++strong;
      const auto pcs = chordPcsFor(*ev);
      if (std::find(pcs.begin(), pcs.end(), normalizePc(n.pitch)) != pcs.end()) ++hits;
    }
    if (prev >= 0) {
      const int d = std::abs(n.pitch - prev);
      if (d > 12) leapPenalty += (d - 12) * 0.6;
    }
    prev = n.pitch;
    if (i + 1 < notes.size()) {
      const auto& nx = notes[i + 1];
      const auto* nev = eventAt(prog, nx.startBeat);
      if (nev) {
        const int target = normalizePc(nev->chord.rootPc);
        if (normalizePc(n.pitch) == normalizePc(target - 1) && normalizePc(nx.pitch) == target) ++leading;
      }
    }
  }
  const double chordScore = strong > 0 ? double(hits) / double(strong) : 0.55;
  double rangeScore = 1.0;
  for (const auto& n : notes) {
    if (n.pitch < rmin || n.pitch > rmax) { rangeScore -= 0.15; if (rangeScore < 0.0) rangeScore = 0.0; }
  }
  const double vl = scoreVoiceLeading(notes);
  const double vlScore = std::clamp(1.0 - vl / 700.0, 0.0, 1.0);
  const double leadScore = std::clamp(0.45 + 0.18 * double(leading), 0.0, 1.0);
  double s = 100.0 * (0.50 * chordScore + 0.20 * vlScore + 0.15 * rangeScore + 0.15 * leadScore) - leapPenalty;
  return std::clamp(s, 0.0, 100.0);
}

double scoreProducer(const std::vector<NoteEvent>& notes, const PlayStyle& st, double length,
                     const std::string& role) {
  if (notes.empty()) return 0.0;
  const auto ons = onsetsOf(notes);
  const double density = double(ons.size()) / std::max(1.0, length);
  const std::string r = lower(role.empty() ? st.role : role);
  const double target = (r == "bass") ? 1.0 : (r == "comping" || r == "accompaniment" ? 1.15 : 1.25);
  const double densityScore = std::clamp(1.0 - std::fabs(density - target) / std::max(0.35, target), 0.0, 1.0);

  std::vector<double> offsets;
  for (double o : ons) {
    const double grid = std::round(o * 4.0) / 4.0;
    offsets.push_back(o - grid);
  }
  const double median = medianOf(offsets);
  double ppScore = 1.0;
  if (st.pushPullBeats < -0.005 || st.pushPullBeats > 0.005) {
    ppScore = std::clamp(1.0 - std::fabs(median - st.pushPullBeats) / 0.14, 0.0, 1.0);
  } else {
    ppScore = std::clamp(1.0 - std::fabs(median) / 0.10, 0.0, 1.0);
  }

  double mean = 0.0;
  for (const auto& n : notes) mean += n.velocity;
  mean /= double(notes.size());
  double var = 0.0;
  for (const auto& n : notes) var += (n.velocity - mean) * (n.velocity - mean);
  var /= double(notes.size());
  const double stdDev = std::sqrt(std::max(0.0, var));
  const double velScore = std::clamp(1.0 - std::fabs(stdDev - 7.0) / 22.0, 0.0, 1.0);

  // Motivic coherence: repeated interval classes between consecutive notes.
  int repeats = 0;
  std::vector<int> intervals;
  for (size_t i = 1; i < notes.size(); ++i) {
    const int iv = notes[i].pitch - notes[i - 1].pitch;
    if (std::find(intervals.begin(), intervals.end(), iv) != intervals.end()) ++repeats;
    intervals.push_back(iv);
  }
  const double coherence = intervals.empty() ? 0.0 : double(repeats) / double(intervals.size());
  const double cohScore = std::clamp(0.35 + coherence * 1.8, 0.0, 1.0);

  return 100.0 * (0.38 * densityScore + 0.30 * ppScore + 0.16 * velScore + 0.16 * cohScore);
}

PlayStyle mk(const char* id, const char* genre, const char* styleName, const char* archetype,
             const char* instrument, const char* role, const char* idiom, const char* rhythm,
             double swing, double humanization, std::vector<std::vector<int>> motifs,
             std::vector<std::vector<double>> rhythms, const char* motifName, bool leadingTone,
             double pushPull, double restProbability, double noteLength, int octave) {
  PlayStyle s;
  s.id = id; s.genre = genre; s.style = styleName; s.styleArchetype = archetype;
  s.instrument = instrument; s.role = role; s.idiom = idiom; s.rhythmicSignature = rhythm;
  s.swing = swing; s.humanization = humanization;
  s.motifCells = std::move(motifs); s.rhythmCells = std::move(rhythms);
  s.motifName = motifName; s.leadingTone = leadingTone; s.pushPullBeats = pushPull;
  s.restProbability = restProbability; s.noteLengthBeats = noteLength; s.registerOctave = octave;
  return s;
}

} // namespace

std::vector<PlayStyle> classicPlayStyles() {
  return {
    // Classic melodic instrument: arch motifs, passing tones, cadential leading tone.
    mk("classic-melody", "melodic", "classic", "classic melodic instrument", "keys", "melody",
       "phrase + cadence", "straight", 0.5, 0.05,
       {{0, 2, 4, 7}, {0, 2, 4, 2}, {0, 4, 2, 7}, {0, 2, 7, 4}},
       {{0.0, 0.5, 1.0, 1.5}, {0.0, 1.0, 1.5, 2.0}, {0.0, 0.75, 1.5, 2.5}, {0.0, 1.0, 2.0, 3.0}},
       "arch", true, 0.0, 0.10, 0.5, 4),
    // Comping archetype: pushed syncopated stabs, voice-led three-note shells.
    mk("classic-comping", "jazz", "classic comping", "classic comping instrument", "keys", "comping",
       "chord-melody + voicing", "swung", 0.62, 0.06,
       {{0, 2, 4}, {0, 3, 4}, {0, 2, 3}},
       {{0.0, 1.5, 2.5}, {0.0, 0.75, 2.0}, {0.0, 1.0, 2.5}},
       "shells", false, -0.05, 0.04, 0.45, 4),
    // Bossa archetype: 3+3+2 syncopation, soft anticipation, root/fifth bass.
    mk("classic-bossa", "latin", "bossa", "classic bossa accompaniment", "guitar", "accompaniment",
       "soft syncopation", "syncopated", 0.5, 0.04,
       {{0, 2, 4}, {0, 4, 2}},
       {{0.0, 0.66, 1.33, 2.0, 2.66}, {0.0, 0.66, 1.33, 2.0}},
       "3-3-2", false, -0.03, 0.08, 0.75, 4),
    // Funk bass archetype: 16th pocket, rests, octave pops, chromatic approach.
    mk("classic-funk-bass", "funk", "funk groove", "classic funk bass archetype", "bass", "bass",
       "pocket + syncopation", "syncopated", 0.55, 0.05,
       {{0, 0, 7, 0, 12, 0, 7, 0}, {0, 0, 7, 0, 12, 0, 7, 0}},
       {{0.0, 0.25, 0.75, 1.0, 1.5, 1.75, 2.5, 3.0, 3.5}, {0.0, 0.5, 0.75, 1.5, 2.0, 2.75, 3.0, 3.5}},
       "pocket", false, -0.04, 0.18, 0.2, 2),
    // Walking bass archetype: quarter-note line, chromatic approach to the next root.
    mk("classic-walking-bass", "jazz", "walking bass", "classic walking-bass archetype", "bass", "bass",
       "walking + turnaround", "swung", 0.58, 0.04,
       {{0, 4, 2, 7}, {0, 2, 4, 5}},
       {{0.0, 1.0, 2.0, 3.0}},
       "walk", true, 0.0, 0.0, 0.92, 3),
    // Groove archetype: laid-back sparse stabs, space between phrases.
    mk("classic-groove", "groove", "classic groove", "classic groove instrument", "percussion",
       "accompaniment", "pocket", "four-on-floor", 0.5, 0.03,
       {{0, 2, 4, 2}, {0, 4, 2, 4}},
       {{0.0, 1.5, 2.5, 3.5}, {0.0, 1.0, 2.0, 3.0}},
       "pocket", false, 0.03, 0.20, 0.55, 4),
  };
}

SessionPlayerResult renderSessionPlayer(const SessionPlayerRequest& request) {
  SessionPlayerResult out;
  out.seed = uint32_t(request.seed);
  out.styleArchetype = request.style.styleArchetype.empty() ? request.style.id : request.style.styleArchetype;
  out.pushPullBeats = request.style.pushPullBeats;

  // Listen to current notation. Exclude generated lanes to prevent feedback.
  Pattern source = request.source;
  SequencerState ctx = request.context;
  ctx.patterns.erase(std::remove_if(ctx.patterns.begin(), ctx.patterns.end(),
                                    [](const Pattern& p) { return isGeneratedNotationLane(p); }),
                     ctx.patterns.end());
  NotationReport analysis;
  if (!isGeneratedNotationLane(source) && !source.notes.empty()) analysis = analyzeNotation(source);
  else analysis = analyzeSequence(ctx, source.id);
  if (analysis.generatedLane) {
    analysis.valid = false;
    analysis.noteCount = 0;
    analysis.chords.clear();
    analysis.progression.clear();
    analysis.romanProgression.clear();
  }
  out.analysis = analysis;

  const int length = request.progressionLengthBeats > 0 ? request.progressionLengthBeats
      : std::max(1, int(std::ceil(source.lengthBeats > 0 ? source.lengthBeats : 16.0)));
  ProgressionOptions po;
  po.lengthBeats = length;
  po.keyRootPc = analysis.scaleRoot >= 0 ? analysis.scaleRoot : 0;
  po.mode = (analysis.scaleMode != "off" && !analysis.scaleMode.empty()) ? analysis.scaleMode : analysis.detectedMode;
  if (po.mode.empty() || po.mode == "unknown") po.mode = "major";
  po.styleArchetype = out.styleArchetype;
  po.seed = request.seed;
  po.cadence = true;
  out.progression = generateProgression(analysis, po);
  if (out.progression.events.empty()) out.progression = generateProgressionForKey(po.keyRootPc, po.mode, po);

  const std::string role = !request.role.empty() ? request.role : request.style.role;
  const int rmin = std::min(request.registerMin, request.registerMax);
  const int rmax = std::max(request.registerMin, request.registerMax);

  // Composer agent: three motif-development takes. Theory/producer agents
  // score each; conductor picks the best deterministic take.
  std::vector<SessionTake> takes;
  for (int v = 0; v < 3; ++v) {
    const uint32_t seed = uint32_t(request.seed) + uint32_t(v) * 7919u + 17u;
    SessionTake take;
    take.notes = composeNotes(out.progression, request.style, po.keyRootPc, po.mode, rmin, rmax,
                              request.velocity, double(length), v, seed, role);
    if (take.notes.empty()) {
      VoicingOptions vo;
      vo.role = role;
      vo.registerMin = rmin;
      vo.registerMax = rmax;
      vo.velocity = request.velocity;
      vo.seed = request.seed + v;
      vo.chordTonesOnly = true;
      vo.smoothVoiceLeading = true;
      take.notes = realizeProgression(out.progression, vo);
    }
    take.variation = v;
    take.motifId = request.style.id + ":v" + std::to_string(v) + ":" + request.style.motifName;
    take.theoryScore = scoreTheory(take.notes, out.progression, po.keyRootPc, po.mode, rmin, rmax);
    take.producerScore = scoreProducer(take.notes, request.style, double(length), role);
    take.totalScore = 0.60 * take.theoryScore + 0.40 * take.producerScore;
    take.rationale = "theory=" + std::to_string(int(take.theoryScore)) +
                     " producer=" + std::to_string(int(take.producerScore)) +
                     " motif=" + take.motifId;
    takes.push_back(std::move(take));
  }

  int best = 0;
  for (int i = 1; i < int(takes.size()); ++i) {
    if (takes[size_t(i)].totalScore > takes[size_t(best)].totalScore + 1e-9) best = i;
  }
  out.takes = takes;
  out.chosenTake = best;
  out.motifId = takes[size_t(best)].motifId;

  Pattern gen;
  gen.id = request.generatedPatternId.empty() ? "session-player" : request.generatedPatternId;
  gen.name = "Session Player";
  gen.channelId = request.channelId.empty() ? "generated.session" : request.channelId;
  gen.laneKind = "melodic";
  gen.lengthBeats = double(length);
  gen.scaleRoot = po.keyRootPc;
  gen.scaleMode = po.mode;
  gen.foldScale = false;
  gen.absolutePads = false;
  gen.notes = takes[size_t(best)].notes;
  for (size_t i = 0; i < gen.notes.size(); ++i) {
    gen.notes[i].id = "sp:" + std::to_string(request.seed) + ":" + std::to_string(i);
  }
  out.generated = std::move(gen);
  out.noFeedback = true;
  out.sourceUnmodified = request.nonDestructive;

  out.agentScores = {
      {"composer", takes[size_t(best)].totalScore, "selected take " + std::to_string(best) + " motif " + out.motifId},
      {"theory-critic", takes[size_t(best)].theoryScore, "chord-tone anchors, voice-leading, leading-tone rubric"},
      {"producer", takes[size_t(best)].producerScore, "density, space, push/pull, velocity, motif coherence"},
      {"conductor", takes[size_t(best)].totalScore, "0.60 theory + 0.40 producer; deterministic best-of-3"},
  };
  return out;
}

} // namespace mpc3000
