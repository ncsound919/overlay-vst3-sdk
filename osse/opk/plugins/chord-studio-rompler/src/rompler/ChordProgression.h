#pragma once

// Chord progression engine: chord tables, detection, generation, MIDI remap,
// step sequencing and band-relay state. Ported from the shared chord engine
// (`shared/chord-engine`) that the JUCE Rompler links, without JUCE:
//
//   juce::String        -> std::string / fixed char buffers
//   juce::var           -> plain snapshot structs + StateWriter/StateReader
//   juce::MidiBuffer    -> opk::EventList
//   juce::CriticalSection / ScopedLock -> std::mutex + lock_guard (message
//                        thread) or try_lock (audio thread)
//   juce::AudioPlayHead -> opk::Transport
//
// The audio thread never blocks: every lock it takes is a try_lock, and the
// hot paths use fixed-capacity note lists.

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <opk/events.h>
#include <opk/process.h>
#include <opk/state.h>

#include "MidiUtil.h"

namespace romp {

struct ChordQuality {
    const char* id;
    const char* label;
    std::vector<int> intervals; // semitones from root, may include octave extensions
};

const std::vector<ChordQuality>& chordQualities();
int chordQualityIndex(const std::string& id);
std::string chordQualityId(int index);

struct ChordStep {
    int root = 0;          // 0=C..11=B
    int quality = 0;       // index into chordQualities()
    int octave = 3;        // base octave, MIDI octave where C4=60
    int inversion = 0;     // 0-3
    bool enabled = true;
    int velocity = 100;     // 1-127
    int probability = 100; // 0-100
    bool accent = false;
};

inline constexpr int kChordSteps = 8;

enum class ChordMode {
    off = 0,
    trigger = 1, // play selected/triggered step as a chord
    sequence = 2 // step through progression on host/clock
};

enum class ChordInputMode {
    off = 0,           // no MIDI remap; incoming MIDI passes through
    noteMap = 1,       // MIDI notes map to progression steps (C2.. = steps)
    rootTranspose = 2, // incoming note transposes progression/chord to that root
    chordTrigger = 3,  // incoming single note triggers current/nearest step chord
    followDetected = 4 // detected live MIDI chord is voiced/followed by the engine
};

struct ChordStyle {
    const char* id;
    const char* name;
    const char* genre;
    const char* feel;      // straight, swung, syncopated, laid-back...
    const char* archetype; // abstracted style archetype
    const char* description;
    // Generation weights/hints
    std::vector<int> degreePool;      // scale degrees 0-6 to prefer
    std::vector<int> qualityByDegree; // quality index per degree (size 7), -1 = default
    bool allowBorrowed = false;
    bool preferSevenths = false;
    // Musicianship
    float swing = 0.0f;       // 0..1
    float humanizeMs = 0.0f;  // timing humanize amount
    float humanizeVel = 0.0f; // 0..1
    int strumMs = 0;         // chord strum spread
    int velAccent = 100;      // base velocity 1-127
    const char* defaultRole = "keys";
};

const std::vector<ChordStyle>& chordStyles();
int chordStyleIndex(const std::string& id);

// Initialises the static chord tables. Call once from the plugin constructor
// (message thread) so the audio thread never triggers their first allocation.
void warmUpChordTables();

struct ChordSnapshot {
    bool enabled = false;
    int mode = 0;      // ChordMode
    int inputMode = 0; // ChordInputMode
    int length = 8;
    int currentStep = 0;
    int rateIndex = 2; // 0=1/4,1=1/8,2=1/16,3=1/32
    bool latch = false;
    int keyRoot = 0; // 0=C..11=B
    int keyScale = 0; // 0=major,1=minor
    int styleIndex = 0;
    int genSeed = 1;
    int remapVelocity = 100; // 1-127, 0=use input velocity
    float gate = 0.92f;      // 0.1..1.5, relative to step length
    int strumMs = 0;        // 0..120
    float humanize = 0.12f;  // 0..1
    int playMode = 0;       // 0=block,1=strum,2=arp-up,3=arp-down
    bool bassSplit = false;
    float swing = 0.0f; // 0..0.6
    int velCurve = 0;   // 0=flat,1=down,2=up,3=accent
    int timingHumanizeMs = 6; // 0..30
    std::array<ChordStep, kChordSteps> steps{};
};

// Every user-facing chord control in one POD, applied under a single
// try_lock on the audio thread. Step fields cover only the parameter-mapped
// values; velocity/probability/accent stay in the engine state.
struct ChordStepControls {
    int root = 0;
    int quality = 0;
    int octave = 3;
    int inversion = 0;
    bool enabled = true;
};

struct ChordControls {
    bool enabled = false;
    int mode = 0;
    int inputMode = 0;
    int length = 8;
    int rateIndex = 2;
    bool latch = false;
    int keyRoot = 0;
    int keyScale = 0;
    int styleIndex = 0;
    int genSeed = 1;
    int remapVelocity = 0;
    float gate = 0.92f;
    int strumMs = 0;
    float humanize = 0.12f;
    int playMode = 0;
    bool bassSplit = false;
    float swing = 0.0f;
    int velCurve = 0;
    int timingHumanizeMs = 6;
    std::array<ChordStepControls, kChordSteps> steps{};
};

// Fixed-capacity note list: no allocation on the audio thread.
struct NoteList {
    static constexpr int kCapacity = 16;
    int notes[kCapacity]{};
    int count = 0;

    void add(int note) noexcept {
        if (count < kCapacity) notes[count++] = note;
    }
    void clear() noexcept { count = 0; }
    void sortUnique() noexcept {
        for (int i = 1; i < count; ++i) {
            const int v = notes[i];
            int j = i - 1;
            while (j >= 0 && notes[j] > v) {
                notes[j + 1] = notes[j];
                --j;
            }
            notes[j + 1] = v;
        }
        int out = 0;
        for (int i = 0; i < count; ++i) {
            if (out == 0 || notes[out - 1] != notes[i]) notes[out++] = notes[i];
        }
        count = out;
    }
    bool contains(int note) const noexcept {
        for (int i = 0; i < count; ++i) {
            if (notes[i] == note) return true;
        }
        return false;
    }
};

struct DetectedChord {
    bool valid = false;
    int rootPc = 0;
    char symbol[32]{};
    char quality[16]{};
    char bass[8]{};
    std::array<int, 12> pitchClasses{};
    int pitchClassCount = 0;
    int noteCount = 0;
};

struct ChordMidiEvent {
    int sampleOffset = 0;
    int note = 60;
    int velocity = 100;
    bool noteOn = true;
};

class ChordProgression {
  public:
    ChordProgression();

    ChordSnapshot getSnapshot() const;
    void setSnapshot(const ChordSnapshot& s);
    // Audio thread: applies a leader progression without blocking.
    bool trySetSnapshot(const ChordSnapshot& s) noexcept;
    // Audio thread: applies all chord controls under one try_lock.
    bool applyControls(const ChordControls& c) noexcept;

    // One-shot step audition. request* is lock-free (message thread);
    // processOneShot runs on the audio thread and schedules the note-off.
    void requestStepTrigger(int index, float velocity, int durationSamples) noexcept;
    void requestReleaseOneShot() noexcept;
    void processOneShot(opk::EventList& midi, int numSamples);

    void setEnabled(bool v);
    void setMode(int mode);
    void setInputMode(int mode);
    void setLength(int len);
    void setCurrentStep(int step);
    void setRateIndex(int idx);
    void setLatch(bool v);
    void setKeyRoot(int root);
    void setKeyScale(int scale);
    void setStyleIndex(int idx);
    void setGenSeed(int seed);
    void setRemapVelocity(int v);
    void setArticulation(float gate, int strumMs, float humanize, int playMode, bool bassSplit,
                         float swing = 0.0f, int velCurve = 0, int timingHumanizeMs = 6);
    void setStep(int index, const ChordStep& step);

    // UI trigger: queue note on/off for a step.
    void triggerStep(int index, float velocity, bool noteOn);
    void triggerNotes(const NoteList& notes, float velocity, bool noteOn, int sampleOffset = 0);

    // Audio thread: drain queued UI events.
    void drainTriggerEvents(opk::EventList& out, int numSamples);

    // Audio thread: generate progression sequencing events.
    void processSequencer(opk::EventList& midi, int numSamples, double sampleRate,
                          const opk::Transport& transport);

    // Audio thread: detect held notes and optionally remap incoming MIDI.
    void processInputMidi(const opk::EventList& input, opk::EventList& output, int numSamples);

    // Generate a progression into current steps (message thread).
    void generateProgression(int styleIndex, int keyRoot, int keyScale, int seed, int length);
    std::string suggestProgression(int styleIndex, int keyRoot, int keyScale, int seed,
                                   int length);

    // Randomize existing progression while keeping musical coherence.
    void randomizeProgression(float amount, bool keepKey, int seed);

    DetectedChord getDetectedChord() const;

    // Returns MIDI notes for a chord step (no bass duplication handling beyond
    // intervals).
    static NoteList notesForStep(const ChordStep& step, int transposeSemitones = 0);

    static DetectedChord detectChord(const std::vector<int>& midiNotes);
    static std::string noteName(int pc);
    static std::string stepLabel(const ChordStep& step);

    // Message thread JSON for the UI bridge.
    std::string toJson() const;
    // State chunk (chord snapshot + steps).
    void writeState(opk::StateWriter& writer) const;
    bool readState(opk::StateReader& reader);

  private:
    void pushEvent(const ChordMidiEvent& e);
    void releaseRemapNotes(opk::EventList& out, int sampleOffset);
    NoteList mapNoteToChord(int midiNote, const ChordSnapshot& snap) const;
    static DetectedChord detectChordInternal(const int* midiNotes, int count);

    mutable std::mutex lock;
    ChordSnapshot state;

    // UI-triggered events, consumed on audio thread.
    static constexpr int kQueueSize = 512;
    std::array<ChordMidiEvent, kQueueSize> queue{};
    std::atomic<int> queueWrite{0};
    std::atomic<int> queueRead{0};

    // Sequencer state (audio thread only)
    double seqPhasePpq = -1.0;
    int seqLastStep = -1;
    std::array<int, NoteList::kCapacity> seqActiveNotes{};
    int seqActiveCount = 0;
    bool seqWasPlaying = false;

    // One-shot audition (audio thread state; the request fields are atomics).
    std::atomic<int> oneShotStep{-1};
    std::atomic<int> oneShotVelocity{0};
    std::atomic<int> oneShotDuration{0};
    std::atomic<bool> releaseRequested{false};
    NoteList autoReleaseNotes;
    int autoReleaseSamples = 0;

    // MIDI input/remap state (audio thread only)
    std::array<bool, 128> heldInputNotes{};
    std::array<int, NoteList::kCapacity> remapActiveNotes{};
    int remapActiveCount = 0;
    int remapSourceNote = -1;
    DetectedChord lastDetected;
};

} // namespace romp
