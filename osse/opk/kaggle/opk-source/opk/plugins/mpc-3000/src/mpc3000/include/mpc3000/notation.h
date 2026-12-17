#pragma once

#include "mpc3000/types.h"

#include <string>
#include <vector>

namespace mpc3000 {

// Symbolic notation model + analysis. This is read-only: it never mutates the
// source Pattern. No meter is currently stored in Pattern; meter is inferred
// (4/4) and reported explicitly rather than invented as source data.
struct ChordAnalysis {
  int rootPc = -1;             // 0=C..11=B, -1 unknown
  int bassPc = -1;             // lowest pitch-class in the chord, -1 unknown
  std::string quality;         // major, minor, diminished, augmented, sus2, sus4, dom7, unknown
  std::string symbol;          // e.g. C, Cm, C7, Csus4
  std::string roman;           // e.g. I, i, V, V7, vi (empty if key unknown)
  std::vector<int> pitchClasses; // distinct pitch classes, ascending
  double startBeat = 0.0;
  double lengthBeat = 0.0;
  int noteCount = 0;
};

struct NotationReport {
  bool valid = false;
  std::string key;             // e.g. C, F#, Bb, unknown
  int scaleRoot = 0;           // pitch class 0..11
  std::string scaleMode = "off"; // major/minor/... or off
  std::string detectedMode;    // major/minor inferred; "unknown" if insufficient
  int meterNumerator = 4;      // inferred default; not stored in Pattern today
  int meterDenominator = 4;    // inferred default; not stored in Pattern today
  double lengthBeats = 0.0;
  int registerMin = -1;        // MIDI, -1 unknown
  int registerMax = -1;
  int registerCenter = -1;
  double density = 0.0;        // notes per beat, 0 for empty
  int noteCount = 0;
  std::vector<ChordAnalysis> chords;       // simple per-beat chord inference
  std::vector<std::string> progression;    // chord symbols in order
  std::vector<std::string> romanProgression;
  std::vector<int> scalePitchClasses;      // scale pcs if known
  bool generatedLane = false;              // source is a generated session/chord lane
};

// Generated lanes are separate and must not feed back into analysis.
inline bool isGeneratedNotationLane(const Pattern& p) {
  return p.channelId == "generated.session" || p.channelId == "generated.chord" ||
         p.id.rfind("session-player", 0) == 0 || p.id.rfind("chord", 0) == 0;
}

NotationReport analyzeNotation(const Pattern& pattern);
NotationReport analyzeSequence(const SequencerState& sequence, const std::string& sourcePatternId = {});
std::string notationReportToJson(const NotationReport& r);

// Small music-theory helpers. Deterministic, no external musicpp dependency.
int normalizePc(int pc);
std::string pitchClassName(int pc);
std::vector<int> scalePitchClasses(int rootPc, const std::string& mode);
std::vector<int> chordPitchClasses(int rootPc, const std::string& quality);
std::string chordSymbol(int rootPc, const std::string& quality);
std::string romanNumeral(int keyRootPc, const std::string& keyMode, int chordRootPc, const std::string& quality);
bool isPitchInScale(int pitch, int scaleRoot, const std::string& mode);

} // namespace mpc3000
