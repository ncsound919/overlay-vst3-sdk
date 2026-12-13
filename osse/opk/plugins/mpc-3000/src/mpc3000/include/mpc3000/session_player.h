#pragma once

#include "mpc3000/chord_engine.h"
#include "mpc3000/notation.h"
#include "mpc3000/types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace mpc3000 {

// Abstracted classic play-style archetype. NOT a named artist, NOT a claim to
// reproduce a copyrighted performance, NOT transcribed solos. Clean-room,
// versioned, local. "identity" is represented as abstracted styleArchetype.
struct PlayStyle {
  std::string id = "classic-melody";
  std::string genre;                  // e.g. jazz, funk, rock, bossa, groove (abstracted)
  std::string style;                  // style within genre
  std::string styleArchetype;         // classic instrument-player archetype, not a real-artist claim
  std::string instrument;             // e.g. keys, bass, guitar, horns, drums
  std::string role = "melody";        // melody|comping|bass|accompaniment
  std::string era;                    // e.g. classic, modern (abstracted)
  std::string rhythmicSignature;      // e.g. straight, swung, syncopated, four-on-floor
  double swing = 0.5;                 // 0.5 straight..0.75 swung
  std::string phrasing;               // e.g. sparse, dense, call-response
  std::string dynamics;               // e.g. steady, accented
  std::string articulation;           // e.g. legato, staccato, comping
  std::string idiom;                  // e.g. chord-melody, walking, turnaround, pocket
  std::string characteristicDevices;  // abstracted devices, not copied material
  double humanization = 0.0;          // deterministic off-RT variation 0..1
  std::string version = "1";

  // Clean-room motif material: scale-degree cells relative to the current chord
  // root, rhythm-cell onset positions (beats inside a chord window), and
  // expressive timing. These are abstracted idioms, not transcriptions.
  std::vector<std::vector<int>> motifCells;
  std::vector<std::vector<double>> rhythmCells;
  std::string motifName = "motif";
  bool leadingTone = true;            // add chromatic leading-tone approach at changes
  bool chromaticApproach = false;     // bass/comping chromatic approach notes
  double restProbability = 0.0;       // seeded space/breath
  double pushPullBeats = 0.0;         // <0 push/anticipate, >0 pull/lay back
  double noteLengthBeats = 0.5;       // default articulation length
  int registerOctave = 4;             // 4 = melody/comping, 2..3 = bass
};

struct SessionPlayerRequest {
  Pattern source;                       // listen to this current notation
  SequencerState context;               // current sequence; generated lanes excluded from analysis
  PlayStyle style;
  std::string generatedPatternId = "session-player"; // separate generated lane
  std::string channelId = "generated.session";
  int seed = 0;                         // seeded randomization; reproducible
  std::string role;                     // overrides style.role if non-empty
  int registerMin = 48;
  int registerMax = 84;
  int velocity = 96;
  int progressionLengthBeats = 0;       // 0 = source.lengthBeats
  int channel = 0;
  bool editable = true;                 // generated notes are normal NoteEvents
  bool nonDestructive = true;           // source untouched
};

struct SessionTake {
  std::vector<NoteEvent> notes;
  double theoryScore = 0.0;             // 0..100 deterministic rubric
  double producerScore = 0.0;           // 0..100 deterministic rubric
  double totalScore = 0.0;
  int variation = 0;
  std::string motifId;
  std::string rationale;
};

struct AgentScore {
  std::string agent;                    // composer | theory-critic | producer | conductor
  double score = 0.0;                   // 0..100
  std::string rationale;
};

struct SessionPlayerResult {
  Pattern generated;                    // separate melodic lane; source not modified
  NotationReport analysis;
  Progression progression;
  uint32_t seed = 0;
  std::string styleArchetype;
  bool noFeedback = true;               // generated lane excluded from analysis
  bool sourceUnmodified = true;
  // Deterministic agent-team output. No LLM / no network / no audio-thread work.
  std::vector<SessionTake> takes;       // candidate takes (editable notes)
  int chosenTake = 0;
  std::string motifId;
  double pushPullBeats = 0.0;
  std::vector<AgentScore> agentScores;
};

// Pure, message-thread/offline. No LLM, no allocation on audio thread, no shadow store.
SessionPlayerResult renderSessionPlayer(const SessionPlayerRequest& request);
std::vector<PlayStyle> classicPlayStyles(); // abstracted seeds; no named artists/IP dumps

} // namespace mpc3000
