#pragma once

#include "mpc3000/channel_strip.h"
#include "mpc3000/chord_engine.h"
#include "mpc3000/commands.h"
#include "mpc3000/dsp.h"
#include "mpc3000/spsc_queue.h"
#include "mpc3000/notation.h"
#include "mpc3000/parameters.h"
#include "mpc3000/session_player.h"
#include "mpc3000/types.h"
#include "mpc3000/output_stage.h"
#include "mpc3000/wav_reader.h"

#include <algorithm>
#include <array>
#include <functional>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cs { class Synth; }

namespace mpc3000 {

struct SampleSlot {
  SampleInfo info;
  /** Original file path when the slot was loaded from disk (empty for memory loads). */
  std::string sourcePath;
  uint32_t waveBaseWords = 0;
  std::vector<Slice> slices;
};

struct PadMapping {
  int slot = -1;
  int slice = -1;
};

/** A bounded, allocation-free string for real-time paths.
 *
 * The sequencer and MIDI-out paths run on the audio thread, where copying a
 * std::string can allocate. Ids are short by construction (the command queue
 * already truncates them), so a fixed buffer plus an explicit length keeps every
 * copy a plain memcpy. */
template <std::size_t N>
class FixedText {
public:
  static constexpr std::size_t capacity = N;

  FixedText() noexcept = default;
  FixedText(const char* text) noexcept { assign(text); } // NOLINT: implicit by design
  FixedText(const std::string& text) noexcept { assign(text); } // NOLINT: implicit by design
  template <std::size_t M>
  FixedText(const FixedText<M>& other) noexcept { assign(other.c_str()); } // NOLINT

  FixedText& operator=(const char* text) noexcept { assign(text); return *this; }
  FixedText& operator=(const std::string& text) noexcept { assign(text); return *this; }
  FixedText& operator=(const FixedText&) noexcept = default;

  void assign(const char* text) noexcept {
    if (text == nullptr) { clear(); return; }
    std::size_t n = 0;
    while (n + 1 < N && text[n] != '\0') { m_data[n] = text[n]; ++n; }
    m_data[n] = '\0';
    m_len = n;
  }
  void assign(const std::string& text) noexcept { assign(text.c_str()); }

  void clear() noexcept { m_data[0] = '\0'; m_len = 0; }
  bool empty() const noexcept { return m_len == 0; }
  const char* c_str() const noexcept { return m_data; }
  std::size_t size() const noexcept { return m_len; }

  bool operator==(const FixedText& other) const noexcept {
    return m_len == other.m_len && std::memcmp(m_data, other.m_data, m_len) == 0;
  }
  bool operator!=(const FixedText& other) const noexcept { return !(*this == other); }
  bool operator==(const char* other) const noexcept {
    if (other == nullptr) return empty();
    std::size_t i = 0;
    for (; i < m_len; ++i) if (other[i] != m_data[i]) return false;
    return other[i] == '\0';
  }
  bool operator!=(const char* other) const noexcept { return !(*this == other); }

private:
  char m_data[N] = {};
  std::size_t m_len = 0;
};

class Engine {
public:
  struct SequencerPlaybackEvent {
    uint8_t on = 0;
    uint8_t pitch = 0;
    uint8_t velocity = 0;
    uint8_t isMelodic = 0;
    int16_t pad = -1;
    int32_t sampleOffset = 0;    // frame offset within render block
    int64_t absoluteSample = 0;  // monotonic engine sample at event time
    double beat = 0.0;           // transport beat at event time
    char patternId[32] = {};
    char noteId[32] = {};
  };

  Engine();
  ~Engine();
  bool pollSequencerPlaybackEvent(SequencerPlaybackEvent& ev) { return m_sequencerPlaybackEvents.tryPop(ev); }

  void reset();
  void setSampleRate(double sampleRate);

  // Audio + clock
  void render(float* outInterleavedStereo, int frames);
  void advanceTransport(int frames);

  // Sample/slice state (host-authoritative, UI-facing)
  bool loadSample(const std::string& path, std::string* error = nullptr);
  bool loadSampleFromMemory(const uint8_t* data, size_t size, const std::string& name,
                            std::string* error = nullptr);
  bool replaceSampleFromMemory(int slotIndex, const uint8_t* data, size_t size, const std::string& name,
                               std::string* error = nullptr);
  bool exportSampleDecoded(int slotIndex, struct DecodedAudio& out) const;
  /** Clears sample slots, pad mappings and pad programs before a fresh import. */
  void clearSamples();
  // Imports audio/program/project files: WAV,SND,PGM,XPM,XPJ,APS,ALL,AKP,ZIP.
  bool importFile(const std::string& path, std::string* error = nullptr);
  // Background-safe: decode/parse without mutating engine state.
  PreparedImport prepareImport(const std::string& path) const;
  // Audio-thread: apply previously prepared import.
  bool applyPreparedImport(const PreparedImport& prepared, std::string* error = nullptr);
  bool selectSlot(int index);
  int currentSlotIndex() const { return m_currentSlot; }
  const std::vector<SampleSlot>& slots() const { return m_slots; }

  const std::optional<SampleInfo>& sample() const { return m_sample; }
  const std::vector<Slice>& slices() const { return m_slices; }
  void setSlices(std::vector<Slice> slices);
  /** Native slice detector for the current slot. Returns and installs slices. */
  std::vector<Slice> detectSlices(const std::string& mode, double threshold = 0.5,
                                  double minTimeMs = 30.0, int regions = 8,
                                  double bars = 1.0, double beats = 4.0, double timeDiv = 4.0);

  // Pads
  // autoRoute: 0=none, 1=by-bank, 2=by-pad-group, 3=single
  bool commitToPads(int bank, int startPad, int rootSlice = 0, bool clearUnmapped = false, int autoRoute = 0);
  /** Maps one pad to a specific sample slot/slice (used by MPC program import). */
  bool assignPadSample(int pad, int slot, int sliceIndex = 0);
  /** Adds a slice to a slot and returns its index. */
  int addSlotSlice(int slot, uint32_t startFrame, uint32_t endFrame);
  void clearPad(int pad);
  /** Returns the slot whose sample name/id matches, or -1. */
  int findSlotByName(const std::string& name) const;
  bool triggerPad(int pad, int velocity, float pan = 0.0f, int cc74 = 0, float releaseBeat = 0.0f);
  void releasePad(int pad);
  void setPadLoop(int pad, bool loop);
  bool padLoop(int pad) const;
  PadState padState(int pad) const;
  const std::array<PadMapping, 128>& padMappings() const { return m_padSlice; }
  void setPadProgram(int pad, const PadProgram& program);
  const PadProgram& padProgram(int pad) const;
  // Sample edit (destructive on current slot/sample buffer)
  bool editSample(const std::string& op, double a = 0.0, double b = 0.0, double c = 0.0, std::string* error = nullptr);
  bool canUndoSampleEdit() const { return !m_sampleUndoStack.empty(); }
  bool undoSampleEdit(std::string* error = nullptr);
  bool canRedoSampleEdit() const { return !m_sampleRedoStack.empty(); }
  bool redoSampleEdit(std::string* error = nullptr);
  size_t sampleUndoDepth() const { return m_sampleUndoStack.size(); }
  size_t sampleRedoDepth() const { return m_sampleRedoStack.size(); }
  // Returns nearest zero crossing frame for the current sample, or -1 if unavailable.
  int64_t findNearestZeroCrossing(uint32_t frame, uint32_t radius = 256) const;

  // Playback: triggers a slice on free DSP voices. Returns first voice or -1.
  int triggerSlice(uint32_t sliceIndex, float velocity = 1.0f);
  int previewRange(uint32_t startFrame, uint32_t endFrame, float velocity = 1.0f);
  void stopPreview();
  void releaseVoice(int voice);
  void beginRelease(int voice);
  void releaseAll();
  void clearNoteRepeatHeld() { m_noteRepeatHeld.fill(false); m_noteRepeatVel.fill(0); }
  int activeVoiceCount() const;
  std::vector<int> activeMidiNotes() const;
  std::vector<int> sequencerActiveMidiNotes() const;

  // State
  TransportState& transport() { return m_transport; }
  const TransportState& transport() const { return m_transport; }
  PerformanceState& performance() { return m_performance; }
  const PerformanceState& performance() const { return m_performance; }
  void setPerformanceState(const PerformanceState& p) { m_performance = p; }
  MixerState& mixer() { return m_mixer; }
  const MixerState& mixer() const { return m_mixer; }
  int melodicMixerChannel() const { return m_melodicMixerChannel; }
  void setMelodicMixerChannel(int ch) { m_melodicMixerChannel = std::clamp(ch, 0, 7); }
  void setMixerChannel(int index, double gainDb, double pan, bool mute, bool solo,
                       const std::string& name = {}, const std::string& color = {},
                       const std::string& source = {}, int sendDest = -1, int sendLevel = -1,
                       float sendA = -1.0f, float sendB = -1.0f,
                       bool hasInsertBypass = false, bool insertBypass = false,
                       bool hasEqBypass = false, bool eqBypass = false);
  std::array<MixerMeter, 11> getMixerMeters() const;
  int getLatencySamples() const;
  double getLatencyMs() const;
  /**
   * Optional per-channel insert callback for hosted processing (PluginProcessor
   * routes this to Vst3Host). Called on the audio thread after the built-in
   * channel inserts and before the channel fader. Must not allocate.
   */
  using ChannelInsertProcessor = std::function<void(int channelIndex, float* interleavedStereo, int frames, bool bypassed)>;
  void setChannelInsertProcessor(ChannelInsertProcessor processor);
  struct FxSlot { std::string type; bool bypass = false; };
  void setFxChain(const std::vector<FxSlot>& slots);
  /** FX chain for a bus: 0 = master, 1 = aux A, 2 = aux B. */
  void setFxChainForBus(int bus, const std::vector<FxSlot>& slots);
  /** FX chain for an aux return: aux 0 = A, 1 = B. */
  void setAuxFxChain(int aux, const std::vector<FxSlot>& slots);
  /**
   * Reads a bus chain back: 0 = master, 1 = aux A, 2 = aux B. Returns a copy so
   * no FxBusState internals escape. Allocates, so call it from the message
   * thread (snapshot building), never per audio block.
   */
  std::vector<FxSlot> fxChainForBus(int bus) const;
  const MemoryState& memory() const { return m_memory; }
  void setMemoryLimits(uint64_t liveCapBytes, uint32_t slotCap);
  const ProjectState& project() const { return m_project; }
  ProjectState& project() { return m_project; }
  ParameterStore& params() { return m_params; }
  const ParameterStore& params() const { return m_params; }
  /** Sets a parameter and mirrors sound-relevant values into the pad programs. */
  void applyParameter(const std::string& id, double normalized);

  // Sequencer (pattern/piano roll playback)
  void setSequencerState(SequencerState state);
  SequencerState& sequencer() { return m_sequencer; }
  const SequencerState& sequencer() const { return m_sequencer; }
  void setSequencerNotes(const std::string& patternId, const std::vector<NoteEvent>& notes);
  void upsertPattern(const Pattern& pattern);

  /**
     Quantizes note starts in a pattern. `strength` 0..1 blends between the
     original and the nearest grid line. Empty patternId = active pattern.
     Returns the number of notes whose start changed.
  */
  int quantizePattern(const std::string& patternId, double gridBeats, double strength);

  /**
     Adds deterministic timing/velocity variation. Timing is ±timingBeats,
     velocity is ±velocityAmount*127. Same seed = same result.
     Returns the number of notes changed.
  */
  int humanizePattern(const std::string& patternId, double timingBeats,
                      double velocityAmount, uint32_t seed);
  // Chord / notation / session-player. Generated output is a separate, editable,
  // reversible melodic lane via upsertPattern; source patterns are not modified.
  NotationReport analyzeNotation(const Pattern& pattern) const;
  NotationReport analyzeCurrentNotation(const std::string& sourcePatternId = {}) const;
  Pattern applyChordProgression(const Progression& progression, const VoicingOptions& options = {}, const std::string& generatedPatternId = "chord");
  SessionPlayerResult applySessionPlayer(const SessionPlayerRequest& request);
  std::vector<std::string> listGeneratedTakes(const std::string& basePatternId) const;
  std::string nextGeneratedTakeId(const std::string& basePatternId) const;
  bool promoteGeneratedTake(const std::string& takePatternId, const std::string& targetPatternId);
  void upsertClip(const ArrangementClip& clip);
  void deleteClip(const std::string& clipId);
  void upsertSection(const SectionMarker& section);
  void deleteSection(const std::string& sectionId);
  void saveArrangement(const SavedArrangement& arrangement);
  bool recallArrangement(const std::string& arrangementId);
  void deleteArrangement(const std::string& arrangementId);
  void setActivePattern(const std::string& patternId);
  void setLoop(bool enabled, double startBeat, double endBeat);
  void setPlayModeSong(bool song);

  std::string saveProjectSnapshot() const;
  bool loadProjectSnapshot(const std::string& json, std::string* error = nullptr);

  struct MidiOutEvent {
    int sampleOffset = 0;
    uint8_t status = 0;    // 0x90 note on, 0x80 note off
    uint8_t data1 = 0;
    uint8_t data2 = 0;
    FixedText<32> channelId; // source channel/synth for plugin-layer routing
  };
  int triggerMelodicNote(int midiNote, int velocity, int sliceIndex = -1, float pan = 0.0f, int cc74 = 0, float releaseBeat = 0.0f, int mixerChannel = 0);
  void releaseMelodicVoice(int voice);
  void releaseMelodicNote(int midiNote);
  void noteOnMelodic(int midiNote, int velocity, const std::string& channelId = "synth");
  void noteOffMelodic(int midiNote, const std::string& channelId = "synth");
  void collectMidiOut(std::vector<MidiOutEvent>& out);

  // Built-in synths
  struct UserSynthPreset { std::string id; std::string name; std::string patchText; };
  cs::Synth* chipStringSynth() { return m_chipStringSynth.get(); }
  const cs::Synth* chipStringSynth() const { return m_chipStringSynth.get(); }
  std::vector<UserSynthPreset>& chipStringUserPresets() { return m_chipStringUserPresets; }
  const std::vector<UserSynthPreset>& chipStringUserPresets() const { return m_chipStringUserPresets; }
  void setActiveSynth(const std::string& name);
  const std::string& activeSynth() const { return m_activeSynth; }

  /** Thread-safe panic: silences all sampler voices, ChipString and emits all-notes-off on stop/switch. */
  void requestPanic() { m_panicRequested.store(true, std::memory_order_relaxed); }

  Dsp& dsp() { return m_dsp; }
  const Dsp& dsp() const { return m_dsp; }

private:
  void flushAllNotes();
  // Releases the voices sounding on a pad without touching the note-repeat hold
  // latch (a repeat's own auto note-off must leave the held pad still held).
  void releasePadVoices(int pad);
  void releasePadMatching(int pad, const FixedText<32>& noteId);
  void writeVoiceRegister(uint8_t voice, uint8_t reg, uint64_t value);
  int allocateVoice();
  int triggerSliceInternal(int slot, const Slice& slice, int sliceIndex, float velocity, int pad, bool loop,
                           std::array<int, 2>& voices, int& voiceCount, float pan = 0.0f, int cc74 = 0, float releaseBeat = 0.0f,
                           double tuneSemis = 0.0, double filterMul = 1.0, double decayMul = 1.0);
  void updateMemory();
  uint32_t wordsPerFrame() const { return m_sampleChannels == 2 ? 2u : 1u; }
  uint32_t sliceStartWord(const SampleSlot& slot, const Slice& slice) const;
  uint32_t sliceEndWord(const SampleSlot& slot, const Slice& slice) const;
  bool loadDecoded(const DecodedAudio& audio, const std::string& name, std::string* error);
  bool compactWaveMemory();
  struct ScheduledTrigger {
    int sampleOffset = 0;
    int pad = -1;          // drum pad 0-63, or -1 for melodic/MIDI
    int velocity = 100;
    bool noteOff = false;
    bool noteRepeat = false; // generated by the pad note-repeat engine, not by the sequencer
    int midiNote = -1;     // melodic MIDI note (0-127), -1 for drum pad triggers
    int midiChannel = 0;   // 0-based channel for MIDI out
    FixedText<32> noteId;    // sequencer note id for note-off matching
    FixedText<32> patternId; // sequencer pattern id
    FixedText<16> channelId; // "drums","pads","midi","synth"
    float pan = 0.0f;      // -1..1
    float releaseBeat = 0.0f;
    int cc74 = 0;
  };
  void scheduleSequencer(double startBeat, double endBeat, int blockFrames, std::vector<ScheduledTrigger>& out);
  void applyAutomation(double beat);
  void scheduleNoteOff(int pad, int64_t framesRemaining);
  void scheduleMelodicNoteOff(int voice, int64_t framesRemaining);

  double m_sampleRate = 44100.0;
  Dsp m_dsp;
  ParameterStore m_params;

  std::vector<SampleSlot> m_slots;
  int m_currentSlot = -1;
  std::optional<SampleInfo> m_sample;
  std::vector<Slice> m_slices;
  uint16_t m_sampleChannels = 0;
  // Multi-level undo for destructive sample edits (capped).
  struct SampleUndoEntry {
    int slot = -1;
    SampleSlot slotState;
    std::vector<Slice> slices;
    std::optional<SampleInfo> sample;
    uint16_t sampleChannels = 0;
    std::vector<uint8_t> wave;
  };
  std::vector<SampleUndoEntry> m_sampleUndoStack;
  std::vector<SampleUndoEntry> m_sampleRedoStack;
  static constexpr size_t kMaxSampleUndo = 8;

  std::array<PadMapping, 128> m_padSlice{};
  std::array<PadState, 128> m_padState{};
  std::array<bool, 128> m_padLoop{};
  std::array<PadProgram, 128> m_padProgram{};
  std::array<int, Dsp::kVoices> m_voicePad{};
  std::array<int, Dsp::kVoices> m_voiceSlot{};
  std::array<int, Dsp::kVoices> m_voiceSlice{};
  // Normalised cutoff/resonance last pushed into each voice's filter
  // registers. A filter.mode change recomputes the registers from these so a
  // note that is already sounding follows the new topology. -1 = no filter.
  std::array<double, Dsp::kVoices> m_voiceFilterCutoffNorm{};
  std::array<double, Dsp::kVoices> m_voiceFilterResNorm{};
  std::array<uint32_t, Dsp::kVoices> m_voiceStartWord{};
  std::array<uint32_t, Dsp::kVoices> m_voiceEndWord{};
  std::array<uint32_t, Dsp::kVoices> m_voiceStep{};
  std::array<int64_t, Dsp::kVoices> m_voiceFramesRemaining{};
  std::array<bool, Dsp::kVoices> m_voiceLoop{};
  std::array<uint64_t, Dsp::kVoices> m_voiceAge{};
  std::array<int, Dsp::kVoices> m_voiceMidiNote{};    // -1 for drum, 0-127 for melodic
  std::array<int, Dsp::kVoices> m_voiceChannel{};      // mixer channel 0-7, -1 = none
  std::array<int64_t, Dsp::kVoices> m_voiceNoteOffFrames{}; // for melodic voices, -1 = none
  std::array<int64_t, Dsp::kVoices> m_voiceReleaseRemaining{}; // release tail frames, -1 = none
  std::array<int64_t, Dsp::kVoices> m_voiceReleaseFrames{};    // configured release frames on trigger
  std::array<int, Dsp::kVoices> m_voiceMuteGroup{};          // 0 = none
  std::array<int, Dsp::kVoices> m_voiceLayer{};              // layer index
  std::array<int, 128> m_padLayerCycle{};                     // for cycle layer play
  std::vector<int> m_previewVoices;

  uint32_t m_waveCursorWords = 0;
  uint32_t m_nextVoice = 0;
  uint64_t m_voiceCounter = 0;
  std::array<bool, Dsp::kVoices> m_voiceActive{};
  std::array<FixedText<32>, Dsp::kVoices> m_voiceNoteId{};
  std::array<FixedText<32>, Dsp::kVoices> m_voicePatternId{};
  std::atomic<bool> m_inRender{false};
  FixedText<32> m_currentTriggerNoteId;
  FixedText<32> m_currentTriggerPatternId;
  uint64_t m_absoluteSample = 0;

  TransportState m_transport;
  bool m_transportWasPlaying = false; // previous block's transport state
  PerformanceState m_performance;
  std::array<bool, 128> m_noteRepeatHeld{};
  std::array<int, 128> m_noteRepeatVel{};
  double m_noteRepeatNextBeat = 0.0;
  MemoryState m_memory;
  ProjectState m_project;
  MixerState m_mixer;
  int m_melodicMixerChannel = 0;
  std::array<ChannelStrip, 8> m_channelStrips{};
  ChannelStrip m_masterStrip;
  std::array<float, 8 * 2 * 32> m_channelRenderBuf{};
  void syncChannelStrips();
  void syncVoiceSends();
  void computeChannelSends(int channelIndex, int& sendDest, int& sendLevel,
                           uint8_t& send2Dest, uint8_t& send2Level) const;
  // Voice filter registers. The frequency word holds k = 2*sin(pi*fc/fs),
  // which both topologies consume; only the authentic Chamberlin loop needs
  // the cut-off held inside its stable k range.
  struct FilterRegisters {
    uint16_t cutoff = 0;  // flt_freq word, low nibble reserved for resonance
    uint8_t resonance = 0;
  };
  FilterRegisters filterRegisters(double cutoffNorm, double resNorm) const;
  // Re-pushes every sounding voice's filter registers after a topology switch.
  void refreshSoundingVoiceFilters();

  struct InsertState {
    float compEnv = 0.0f;
    int crushCounter = 0;
    float holdL = 0.0f;
    float holdR = 0.0f;
  };
  std::array<std::array<InsertState, 4>, 8> m_insertState{};
  void processChannelInserts(int channelIndex, float* interleavedStereo, int frames);
  ChannelInsertProcessor m_channelInsertProcessor;

  struct MeterAccum { double sumSqL=0,sumSqR=0,sumLR=0,sumLL=0,sumRR=0; float peakL=0,peakR=0; int count=0; };
  std::array<MeterAccum, 11> m_meterAccum{}; // 0-7 ch, 8 busA, 9 busB, 10 master
  std::array<MixerMeter, 11> m_meterSnapshot{};
  void pushMeter(int idx, const float* interleavedStereo, int frames);
  void publishMeters();
  static constexpr int kFxCombCount = 4;
  static constexpr int kFxAllpassCount = 2;
  struct FxComb { std::array<float, 4096> buf{}; int pos = 0; float filter = 0.0f; };
  struct FxAllpass { std::array<float, 2048> buf{}; int pos = 0; };
  struct FxBusState {
    std::array<FxSlot, 8> slots{};
    int slotCount = 0;
    std::vector<float> delayL;
    std::vector<float> delayR;
    int delayPos = 0;
    FxBusState() : delayL(192000, 0.0f), delayR(192000, 0.0f) {}
    float filterL = 0.0f;
    float filterR = 0.0f;
    int crushCounter = 0;
    float holdL = 0.0f;
    float holdR = 0.0f;
    float compEnv = 0.0f;
    std::array<float, 4096> chorusL{};
    std::array<float, 4096> chorusR{};
    int chorusPos = 0;
    float chorusPhase = 0.0f;
    std::array<float, 4> phaserL{};
    std::array<float, 4> phaserR{};
    float phaserPhase = 0.0f;
    std::array<FxComb, kFxCombCount> combL{};
    std::array<FxComb, kFxCombCount> combR{};
    std::array<FxAllpass, kFxAllpassCount> allpassL{};
    std::array<FxAllpass, kFxAllpassCount> allpassR{};
  };
  FxBusState m_fxMaster;
  FxBusState m_fxAuxA;
  FxBusState m_fxAuxB;

  void processFxBus(FxBusState& fx, float& l, float& r);
  void processMasterFx(float& l, float& r) { processFxBus(m_fxMaster, l, r); }

  SequencerState m_sequencer;
  // Digital/inspired output-stage character scaffold (not hardware-validated).
  OutputStage m_outputStage;
  double m_lastScheduleBeat = 0.0;
  bool m_hasScheduleBeat = false;
  struct PadNoteOff {
    int pad = -1;
    int64_t framesRemaining = -1;
    char noteId[32] = {};
    char patternId[32] = {};
    char channelId[16] = {};
  };
  static constexpr int kMaxScheduledPadNoteOffs = 512;
  std::array<PadNoteOff, kMaxScheduledPadNoteOffs> m_padNoteOffs{}; // bounded auto note-offs, -1 = none
  std::vector<MidiOutEvent> m_midiOut;
  std::atomic<bool> m_panicRequested{false};
  std::vector<ScheduledTrigger> m_pendingNoteOffs; // melodic note-offs crossing block boundaries
  // Reused render scratch. Reserved on setSampleRate so the audio callback does
  // not allocate a fresh trigger list / synth buffer every block.
  std::vector<ScheduledTrigger> m_renderTriggers;
  std::vector<ScheduledTrigger> m_pendingNoteOffScratch;
  std::vector<float> m_synthScratchL;
  std::vector<float> m_synthScratchR;
  std::array<std::atomic<uint8_t>, 128> m_sequencerActiveNoteCount{};
  SpscQueue<SequencerPlaybackEvent, 256> m_sequencerPlaybackEvents;
  uint64_t m_playbackNoteSeq = 0;
  int m_melodicRootNote = 60; // C4 = root for pitched sample playback
  std::unique_ptr<cs::Synth> m_chipStringSynth;
  std::string m_activeSynth = "chipstring";
  std::vector<UserSynthPreset> m_chipStringUserPresets; // "chipstring", "supersynth-vst3", "sampler"

};

} // namespace mpc3000
