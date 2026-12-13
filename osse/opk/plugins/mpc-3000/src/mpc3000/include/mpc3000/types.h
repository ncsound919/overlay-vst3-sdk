#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mpc3000 {

struct SampleInfo {
  std::string id;
  std::string name;
  uint32_t frames = 0;
  uint16_t channels = 0;
  uint32_t sampleRate = 0;
};

struct Slice {
  uint32_t index = 0;
  uint32_t startFrame = 0;
  uint32_t endFrame = 0;
  float confidence = 1.0f;
};

enum class PadPlayMode : uint8_t { OneShot = 0, NoteOn = 1, NoteOff = 2 };
enum class LayerPlayMode : uint8_t { Velocity = 0, Cycle = 1, Random = 2 };

struct PadLayer {
  int sampleSlot = -1;   // -1 = use pad mapping/current slot
  int sliceIndex = -1;   // -1 = inherit pad mapping
  int velocityMin = 0;
  int velocityMax = 127;
  double levelDb = 0.0;
  double pan = 0.0;      // -1..1
  double tuneSemis = 0.0;
  double fineCents = 0.0;
};

enum class PadFilterType : uint8_t { Lowpass = 0, Highpass = 1, Bandpass = 2, Off = 3 };
struct PadProgram {
  PadPlayMode playMode = PadPlayMode::OneShot;
  bool padPoly = true;
  int muteGroup = 0;     // 0 = none, 1-32
  std::array<int, 4> muteTargets{-1, -1, -1, -1};
  std::array<int, 4> simultaneous{-1, -1, -1, -1};
  LayerPlayMode layerPlay = LayerPlayMode::Velocity;
  std::array<PadLayer, 4> layers{};
  // simple envelopes/filter (normalized/real-ish values)
  double ampAttackMs = 0.0;
  double ampDecayMs = 0.0;
  double ampSustain = 1.0;
  double ampReleaseMs = 30.0;
  PadFilterType filterType = PadFilterType::Lowpass;
  double filterCutoffHz = 18000.0;
  double filterRes = 0.0;
  double filterEnvDepth = 0.0;
  double filterEnvDecayMs = 200.0;  // filter sweep time; independent of amp decay
  /** Mixer channel index 0-7. */
  int channel = 0;
};

struct MixerInsertSlot {
  std::string id;
  std::string name;
  /** Built-in insert type: ""/"none", "comp", "sat", "crush". */
  std::string type;
  bool enabled = true;
};

struct MixerChannelState {
  std::string name;
  std::string color = "#5aa2e8";
  std::string source = "Program";
  double gainDb = 0.0;
  double pan = 0.0; // -1..1
  bool mute = false;
  bool solo = false;
  bool insertBypass = false;
  bool eqBypass = false;
  int sendDest = 15;   // 0-7 individual outs, 15 = none (MAME L7A1045)
  int sendLevel = 0;   // 0-255
  float sendA = 0.0f;  // Aux A send, 0..1
  float sendB = 0.0f;  // Aux B send, 0..1
  std::array<MixerInsertSlot, 4> inserts{};
};

struct MixerMeter {
  float peakL = 0.0f;
  float peakR = 0.0f;
  float rmsL = 0.0f;
  float rmsR = 0.0f;
  float correlation = 1.0f;
};

struct MixerState {
  std::array<MixerChannelState, 8> channels{};
  MixerChannelState master{};
  std::array<MixerChannelState, 2> buses{}; // Aux A/B return buses
  int selectedChannel = 0; // 0-7, 8=master, 9=busA, 10=busB
};

struct PadState {
  int pad = 0;
  bool active = false;
  int voices = 0;
  int sliceIndex = -1;
  float lastVelocity = 0.0f;
};

struct TransportState {
  bool playing = false;
  bool recording = false;
  double positionBeats = 0.0;
  double tempo = 120.0;
  double swing = 50.0;
  int sequence = 1;
  bool playModeSong = false;
  std::string activePatternId;
  std::string queuedPatternId;
  bool loopEnabled = true;
  double loopStartBeat = 0.0;
  double loopEndBeat = 16.0;
};

enum class NoteRepeatRate : uint8_t { N1_4=0, N1_8, N1_16, N1_32, N1_8T, N1_16T, N1_32T };
enum class SixteenLevelsMode : uint8_t { Off=0, Velocity, Tune, Filter, Decay };
struct PerformanceState {
  bool noteRepeatEnabled = false;
  NoteRepeatRate noteRepeatRate = NoteRepeatRate::N1_16;
  bool noteRepeatLatch = false;
  bool halfLevel = false;
  bool fullLevel = false;
  SixteenLevelsMode sixteenLevelsMode = SixteenLevelsMode::Off;
  int sixteenLevelsPad = 0;
  bool padMuteMode = false;
  std::array<bool, 128> mutedPads{};
};

struct MemoryState {
  uint64_t liveBytes = 0;
  uint64_t liveCap = 0;
  uint32_t slotsUsed = 0;
  uint32_t slotsCap = 128;
};

struct ProjectState {
  std::string name = "Untitled";
  std::string sampleId;
  int bank = 0;
  int startPad = 0;
  /** 0 = drum program, 1 = chromatic sample program. */
  int programMode = 0;
};

struct NoteEvent {
  std::string id;
  int pitch = 0;       // drum: pad-within-bank 0-15 (absolute 0-63 when Pattern::absolutePads), melodic: MIDI note
  double startBeat = 0.0;
  double lengthBeat = 0.25;
  int velocity = 100;
  double pan = 0.0;        // -1..1
  double releaseBeat = 0.0; // extra release tail in beats
  int cc74 = 0;             // 0..127
  bool mute = false;
};

struct AutomationPoint {
  double beat = 0.0;
  double value = 0.0; // 0..1
  bool hasHandleIn = false;
  double handleInBeat = 0.0;
  double handleInValue = 0.0;
  bool hasHandleOut = false;
  double handleOutBeat = 0.0;
  double handleOutValue = 0.0;
};

struct AutomationLane {
  std::string id;
  std::string target; // cc:74, param:filter.cutoff
  std::vector<AutomationPoint> points;
  bool enabled = true;
  std::string curve = "linear"; // linear|step|smooth
  double tension = 0.5; // 0..1 for smooth curves
};

struct Pattern {
  std::string id;
  std::string name;
  double lengthBeats = 16.0;
  std::string channelId = "drums";
  std::string laneKind = "drum"; // drum|melodic
  std::vector<NoteEvent> notes;
  std::vector<AutomationLane> automationLanes;
  int scaleRoot = 0;
  std::string scaleMode = "off";
  bool foldScale = false;
  /** When true, drum NoteEvent::pitch is an absolute pad index 0-63. */
  bool absolutePads = false;
  // Generated/take provenance (optional; backward-compatible).
  std::string generatedFrom; // source pattern id
  std::string takeGroupId;   // base generated pattern id
  int takeIndex = 0;         // 0 = main/unspecified, >=1 take
  bool isComp = false;
};

struct ArrangementClip {
  std::string id;
  std::string patternId;
  int trackIndex = 0;
  double startBeat = 0.0;
  double lengthBeat = 16.0;
  double offsetBeat = 0.0;
  bool mute = false;
};

/** Named song section: a labelled beat range over the clip timeline. */
struct SectionMarker {
  std::string id;
  std::string name;
  double startBeat = 0.0;
  double lengthBeats = 4.0;
  std::string color;
};

/** Named snapshot of the clip timeline (patterns are shared, not copied). */
struct SavedArrangement {
  std::string id;
  std::string name;
  std::vector<ArrangementClip> clips;
};

/** Persisted arrangement lane metadata (playlist rows). */
struct Track {
  std::string id;
  std::string name;
  std::string color;
  int mixerChannel = -1; // index into the 8 mixer channels, or -1
  bool mute = false;
  bool solo = false;
};

struct SequencerState {
  std::vector<Pattern> patterns;
  std::vector<ArrangementClip> clips;
  std::vector<Track> tracks;
  std::vector<SectionMarker> sections;
  std::vector<SavedArrangement> arrangements;
  std::string selectedPatternId;
  std::string activePatternId;
  bool playModeSong = false; // false=pattern, true=song
};

} // namespace mpc3000
