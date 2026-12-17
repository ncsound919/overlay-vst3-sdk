#pragma once

#include "mpc3000/notation.h"
#include "mpc3000/types.h"

#include <string>
#include <vector>

namespace mpc3000 {

// Chord / progression engine. Own types (not invented third-party API).
// musicpp is NOT required. Generation is deterministic given options + seed.
struct Chord {
  int rootPc = 0;               // 0=C..11=B
  std::string quality = "major"; // major/minor/diminished/augmented/sus2/sus4/dom7/maj7/min7
  std::string symbol;           // e.g. C, Cm, C7
  std::string roman;            // e.g. I, vi, V7
  std::vector<int> pitchClasses; // ascending pitch classes
};

struct ProgressionEvent {
  Chord chord;
  double startBeat = 0.0;
  double lengthBeat = 4.0;
  int bassPc = -1;              // -1 = chord root
  int inversion = 0;            // 0..3
  double velocityScale = 1.0;
};

struct Progression {
  std::string id;
  std::string key = "C";
  int keyRootPc = 0;
  std::string mode = "major";   // major/minor/...
  double lengthBeats = 16.0;
  int meterNumerator = 4;
  int meterDenominator = 4;
  std::string styleArchetype;   // abstracted, not named artist
  std::vector<ProgressionEvent> events;
};

struct ProgressionOptions {
  int lengthBeats = 16;
  int keyRootPc = 0;
  std::string mode = "major";
  std::string styleArchetype = "classic-functional";
  int seed = 0;
  int chordLengthBeats = 4;
  bool cadence = true;
  bool secondaryDominants = false;
};

struct VoicingOptions {
  std::string role = "melody";   // melody|comping|bass|accompaniment
  int registerMin = 48;          // MIDI
  int registerMax = 84;
  int channel = 0;
  int velocity = 96;
  double noteLengthBeats = 1.0;  // melody grid
  bool chordTonesOnly = true;    // prefer chord/scale membership
  int seed = 0;
  double humanizeBeats = 0.0;    // deterministic small timing offset, off RT
  double humanizeVelocity = 0;   // deterministic velocity variation 0..1
  bool smoothVoiceLeading = true;
};

Chord makeChord(int rootPc, const std::string& quality, int keyRootPc = 0, const std::string& keyMode = "major");
Progression generateProgression(const NotationReport& source, const ProgressionOptions& options = {});
Progression generateProgressionForKey(int keyRootPc, const std::string& mode, const ProgressionOptions& options = {});

// Realize a Progression into melodic NoteEvents. Separate, reversible layer.
std::vector<NoteEvent> realizeProgression(const Progression& progression, const VoicingOptions& options = {});

// Simple measurable voice-leading score; lower = smoother. Not a human-quality guarantee.
double scoreVoiceLeading(const std::vector<NoteEvent>& notes);
int nearestChordTone(int pitch, const std::vector<int>& chordPcs, int registerMin, int registerMax);

} // namespace mpc3000
