#pragma once

// Chop Station engine, JUCE-free.
//
// Ported from the JUCE plugin's `Source/Dsp/ChopEngine.h` (E:\VST PLUGINS\
// Chop-Station). The sampler voice, slicing, zones, sequencer, note repeat,
// arpeggiator, resampling capture and master FX are the original algorithms;
// only the framework plumbing changed:
//
//   juce::AudioBuffer<float>   -> chopstation::AudioBuffer
//   juce::File                -> std::string path
//   juce::SpinLock            -> std::mutex; the audio thread only try-locks
//                                (it never waits on the message thread)
//   juce::Reverb              -> csdsp::Reverb (Freeverb-family)
//   juce::Random              -> deterministic xorshift Rng (OPK rule 8)
//   juce::AudioFormatManager  -> WavFile.h loader
//   juce::MidiBuffer          -> opk::Event list
//
// Threading: sample data, slice maps and zone mappings live behind dataLock.
// The message thread takes the lock; the audio thread try-locks at note-on and
// drops the note if a load is in flight. Voices hold shared_ptr references to
// their sample so a zone can be replaced while a voice is playing; retired
// samples are parked in a message-thread list and freed only when no voice can
// still reach them (the audio thread never frees memory).

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <opk/events.h>

#include "AudioBuffer.h"
#include "Csdsp.h"
#include "WavFile.h"

namespace chopstation {

inline constexpr int maxSlices = 32;
inline constexpr int maxVoices = 24;
inline constexpr int numSteps = 16;
inline constexpr int maxZones = 4;
inline constexpr int maxChunk = 1024;
inline constexpr int maxArpHeld = 16;

inline constexpr double kTwoPi = 6.28318530717958647692;

// Seeded xorshift: deterministic per instance (OPK rule 8). The original used
// juce::Random, whose sequence is not reproducible between runs.
struct Rng {
    std::uint32_t state{0x5EED1234u};

    std::uint32_t next() noexcept {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }

    int nextInt(int bound) noexcept {
        return bound <= 0 ? 0 : static_cast<int>(next() % static_cast<std::uint32_t>(bound));
    }
};

inline std::string fileNameOf(const std::string& path) {
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

struct Settings {
    float pitch{0.0f};
    float fine{0.0f};
    float gain{1.0f};
    float pan{0.0f};
    bool reverse{false};
    float attack{0.002f};
    float decay{0.35f};
    float sustain{1.0f};
    float release{0.08f};
    int choke{0};
    int filterType{1};
    float cutoff{18000.0f};
    float resonance{1.0f};
    float drive{0.0f};
    float bits{16.0f};
    float stretch{1.0f};
    bool lofi{false};
    float lofiBits{12.0f};
    int lofiRate{1};
    float delayMix{0.0f};
    float delayTime{0.25f};
    float delayFb{0.35f};
    float reverbMix{0.0f};
    float masterGain{0.85f};
    float bpm{120.0f};
    bool seqPlaying{false};
    float swing{50.0f}; // 50 = straight, up to 75 = maximum shuffle
    bool noteRepeat{false};
    float repeatRate{4.0f}; // repeats per beat: 1 = 1/4, 2 = 1/8, 4 = 1/16, 8 = 1/32

    // --- MPC gap closure -------------------------------------------------
    int chopMode{0};      // 0 threshold, 1 grid, 2 manual
    int gridDivisions{8}; // grid chop: equal slices across the sample
    int warpMode{0};      // 0 off, 1 tempo-locked to the host clock
    float srcTempo{120.0f};
    int scaleType{0};
    bool arpOn{false};
    int arpMode{0};
    float arpRate{4.0f};
    int arpOctaves{1};
    float arpGate{0.6f};
    bool syncToHost{true};
    float hostBpm{0.0f};
    double ppq{-1.0};
    bool hostPlaying{false};
};

// One sample zone: a loaded sample with its own slice map and mapping rules.
struct Zone {
    std::shared_ptr<AudioBuffer> buffer;
    std::string file;
    double rate{0.0};
    int sliceStart[maxSlices]{};
    int sliceCount{0};
    int keyLo{0}, keyHi{127};
    int velLo{1}, velHi{127};
    int rrGroup{0};
    int rootNote{-1};
    float gain{1.0f};
};

class Engine {
  public:
    Engine() {
        for (auto& v : stepVel) v.store(0.8f);
        for (auto& st : steps) st.store(false);
    }

    // ----------------------------------------------------------- lifecycle
    void prepare(double sr, int /*maxBlock*/) {
        // Never let a non-positive host rate through: it feeds divisions
        // (resample ratio, grain/sequencer timing) that must stay finite.
        sampleRate = sr > 0.0 ? sr : 1.0;
        delayLine.prepare(static_cast<int>(sampleRate * 2.0) + 8);
        delaySendLine.prepare(static_cast<int>(sampleRate * 2.0) + 8);
        reverb.prepare(sampleRate);
        reverbSend.prepare(sampleRate);

        const int capSeconds = 30;
        captureBuffer.setSize(2, std::max(4800, static_cast<int>(sampleRate * capSeconds)));
        captureBuffer.clear();
        captureWrite.store(0);
        captureActive.store(false);
        reset();
    }

    void reset() {
        for (auto& v : voices) v = Voice();
        delayLine.clear();
        delaySendLine.clear();
        reverb.reset();
        reverbSend.reset();
        seqIndex = 0;
        seqAccum = 0.0;
        lastHostStep = -1;
        arpAccum = 0.0;
        arpStep = 0;
        arpDir = 1;
        arpOctave = 0;
        arpGateRemain = -1;
        arpActiveNote = -1;
        for (auto& c : rrCounter) c = 0;
    }

    double getSampleRate() const noexcept { return sampleRate; }

    // ------------------------------------------------------------- samples
    bool loadFile(const std::string& path, std::string& error) {
        if (!loadZone(0, path, error)) return false;
        reslice(0.45f, maxSlices, currentChopMode.load(), currentGridCount.load());
        return true;
    }

    // Load one sample zone (0..maxZones-1). Zone 0 is the primary sample used
    // by the waveform/slice view and by the state file.
    bool loadZone(int index, const std::string& path, std::string& error) {
        if (index < 0 || index >= maxZones) {
            error = "Zone index out of range";
            return false;
        }

        LoadedWav wav = loadWav(path);
        if (!wav.ok()) {
            error = "Unsupported or unreadable audio file";
            return false;
        }

        auto buffer = std::make_shared<AudioBuffer>(std::move(wav.buffer));
        const double rate = wav.sampleRate > 0.0 ? wav.sampleRate : sampleRate;

        {
            const std::lock_guard<std::mutex> lock(dataLock);
            auto& z = zones[static_cast<std::size_t>(index)];
            retireLocked(z.buffer);
            z.buffer = std::move(buffer);
            z.file = path;
            z.rate = rate;
            if (index != 0) {
                // A freshly loaded layer defaults to a full-range zone that
                // stacks with what is already loaded; the mapping is edited
                // through setZoneMapping (keygroups, layers, round robin).
                z.keyLo = 0;
                z.keyHi = 127;
                z.velLo = 1;
                z.velHi = 127;
                z.rrGroup = 0;
                z.rootNote = -1;
            }
            sampleGeneration.fetch_add(1, std::memory_order_release);
        }

        reslice(0.45f, maxSlices, currentChopMode.load(), currentGridCount.load());
        error.clear();
        return true;
    }

    void clearZone(int index) {
        if (index < 0 || index >= maxZones) return;
        const std::lock_guard<std::mutex> lock(dataLock);
        retireLocked(zones[static_cast<std::size_t>(index)].buffer);
        zones[static_cast<std::size_t>(index)] = Zone();
        sampleGeneration.fetch_add(1, std::memory_order_release);
    }

    void setZoneMapping(int index, int keyLo, int keyHi, int velLo, int velHi, int rrGroup,
                        int rootNote, float gain) {
        if (index < 0 || index >= maxZones) return;
        const std::lock_guard<std::mutex> lock(dataLock);
        auto& z = zones[static_cast<std::size_t>(index)];
        z.keyLo = std::clamp(keyLo, 0, 127);
        z.keyHi = std::clamp(keyHi, z.keyLo, 127);
        z.velLo = std::clamp(velLo, 1, 127);
        z.velHi = std::clamp(velHi, z.velLo, 127);
        z.rrGroup = std::clamp(rrGroup, 0, 8);
        z.rootNote = std::clamp(rootNote, -1, 127);
        z.gain = std::clamp(gain, 0.0f, 4.0f);
    }

    int getZoneKeyLo(int index) const { return readZoneInt(index, 0); }
    int getZoneKeyHi(int index) const { return readZoneInt(index, 1); }
    int getZoneVelLo(int index) const { return readZoneInt(index, 2); }
    int getZoneVelHi(int index) const { return readZoneInt(index, 3); }
    int getZoneRrGroup(int index) const { return readZoneInt(index, 4); }
    int getZoneRootNote(int index) const { return readZoneInt(index, 5); }

    float getZoneGain(int index) const {
        if (index < 0 || index >= maxZones) return 1.0f;
        const std::lock_guard<std::mutex> lock(dataLock);
        return zones[static_cast<std::size_t>(index)].gain;
    }

    bool isZoneLoaded(int index) const {
        if (index < 0 || index >= maxZones) return false;
        const std::lock_guard<std::mutex> lock(dataLock);
        return zones[static_cast<std::size_t>(index)].buffer != nullptr;
    }

    std::string getZoneFile(int index) const {
        if (index < 0 || index >= maxZones) return {};
        const std::lock_guard<std::mutex> lock(dataLock);
        return zones[static_cast<std::size_t>(index)].file;
    }

    int getZoneHits(int index) const {
        return (index >= 0 && index < maxZones)
                   ? zoneHits[static_cast<std::size_t>(index)].load(std::memory_order_relaxed)
                   : 0;
    }

    void reslice(float sensitivity, int wanted) {
        reslice(sensitivity, wanted, currentChopMode.load(), currentGridCount.load());
    }

    // mode: 0 threshold (transient detection), 1 grid, 2 manual markers.
    void reslice(float sensitivity, int wanted, int mode, int gridDivisions) {
        std::shared_ptr<AudioBuffer> buffers[maxZones];
        double rates[maxZones]{};
        {
            const std::lock_guard<std::mutex> lock(dataLock);
            for (int i = 0; i < maxZones; ++i) {
                buffers[static_cast<std::size_t>(i)] = zones[static_cast<std::size_t>(i)].buffer;
                rates[static_cast<std::size_t>(i)] = zones[static_cast<std::size_t>(i)].rate;
            }
        }

        int starts[maxZones][maxSlices]{};
        int counts[maxZones]{};

        for (int z = 0; z < maxZones; ++z) {
            const auto& buffer = buffers[static_cast<std::size_t>(z)];
            if (buffer == nullptr) continue;

            auto& dst = starts[static_cast<std::size_t>(z)];
            int count = 0;
            int zoneMode = mode;

            if (zoneMode == 2) {
                count = buildManualSlices(buffer->getNumSamples(), dst);
                if (count < 2) zoneMode = 0; // no markers yet: fall back to detection
            }

            if (zoneMode == 1) {
                count = std::clamp(gridDivisions, 1, maxSlices);
                const int total = buffer->getNumSamples();
                for (int i = 0; i < count; ++i) {
                    dst[static_cast<std::size_t>(i)] =
                        static_cast<int>(static_cast<std::int64_t>(total) * i / count);
                }
            } else if (zoneMode == 0) {
                auto found = csdsp::detectSlices(
                    buffer->getReadPointer(0), buffer->getNumSamples(),
                    rates[static_cast<std::size_t>(z)] > 0.0 ? rates[static_cast<std::size_t>(z)]
                                                            : sampleRate,
                    sensitivity, 0.05f);
                const int keep = std::clamp(wanted, 1, maxSlices);
                if (static_cast<int>(found.size()) > keep) found.resize(static_cast<std::size_t>(keep));
                count = static_cast<int>(found.size());
                for (int i = 0; i < maxSlices; ++i) {
                    dst[static_cast<std::size_t>(i)] =
                        i < count ? found[static_cast<std::size_t>(i)] : buffer->getNumSamples();
                }
            }

            counts[static_cast<std::size_t>(z)] = count;
        }

        const std::lock_guard<std::mutex> lock(dataLock);
        for (int z = 0; z < maxZones; ++z) {
            if (buffers[static_cast<std::size_t>(z)] == nullptr) {
                zones[static_cast<std::size_t>(z)].sliceCount = 0;
                continue;
            }
            zones[static_cast<std::size_t>(z)].sliceCount = counts[static_cast<std::size_t>(z)];
            for (int i = 0; i < maxSlices; ++i) {
                zones[static_cast<std::size_t>(z)].sliceStart[i] =
                    starts[static_cast<std::size_t>(z)][i];
            }
        }
        sliceCount0.store(zones[0].sliceCount, std::memory_order_release);
    }

    // Manual chop markers (sample fraction 0..1) for chop mode 2.
    void setManualMarker(int index, float fraction) {
        if (index < 0 || index >= maxSlices) return;
        manualFrac[static_cast<std::size_t>(index)].store(std::clamp(fraction, 0.0f, 1.0f));
        if (index + 1 > manualCount.load()) manualCount.store(index + 1);
    }

    float getManualMarker(int index) const {
        return (index >= 0 && index < maxSlices) ? manualFrac[static_cast<std::size_t>(index)].load()
                                                : 0.0f;
    }

    void setManualMarkerCount(int count) {
        manualCount.store(std::clamp(count, 0, maxSlices));
    }

    int getManualMarkerCount() const { return manualCount.load(); }

    std::shared_ptr<AudioBuffer> getSample() const {
        const std::lock_guard<std::mutex> lock(dataLock);
        return zones[0].buffer;
    }

    std::string getLoadedFile() const {
        const std::lock_guard<std::mutex> lock(dataLock);
        return zones[0].file;
    }

    int getSliceCount() const { return sliceCount0.load(std::memory_order_acquire); }

    void getSliceStarts(std::vector<int>& dest) const {
        const std::lock_guard<std::mutex> lock(dataLock);
        dest.assign(zones[0].sliceStart,
                    zones[0].sliceStart + std::max(1, zones[0].sliceCount));
    }

    double getFileRate() const {
        const std::lock_guard<std::mutex> lock(dataLock);
        return zones[0].rate;
    }

    std::uint32_t getSampleGeneration() const noexcept {
        return sampleGeneration.load(std::memory_order_acquire);
    }

    // ---------------------------------------------------------- sequencer
    void setStep(int index, bool on) {
        if (index >= 0 && index < numSteps) steps[static_cast<std::size_t>(index)].store(on);
    }

    bool getStep(int index) const {
        return index >= 0 && index < numSteps && steps[static_cast<std::size_t>(index)].load();
    }

    int getStepMask() const {
        int mask = 0;
        for (int i = 0; i < numSteps; ++i) {
            if (steps[static_cast<std::size_t>(i)].load()) mask |= 1 << i;
        }
        return mask;
    }

    void setStepMask(int mask) {
        for (int i = 0; i < numSteps; ++i) {
            steps[static_cast<std::size_t>(i)].store((mask & (1 << i)) != 0);
        }
    }

    void setStepVelocity(int index, float velocity) {
        if (index >= 0 && index < numSteps) {
            stepVel[static_cast<std::size_t>(index)].store(std::clamp(velocity, 0.0f, 1.0f));
        }
    }

    float getStepVelocity(int index) const {
        return (index >= 0 && index < numSteps) ? stepVel[static_cast<std::size_t>(index)].load()
                                               : 0.0f;
    }

    void setSliceMuteGroup(int slice, int group) {
        if (slice >= 0 && slice < maxSlices) {
            sliceGroup[static_cast<std::size_t>(slice)].store(std::clamp(group, 0, 8));
        }
    }

    int getSliceMuteGroup(int slice) const {
        return (slice >= 0 && slice < maxSlices) ? sliceGroup[static_cast<std::size_t>(slice)].load()
                                                : 0;
    }

    void setSliceDelaySend(int slice, float amount) {
        if (slice >= 0 && slice < maxSlices) {
            sliceDelaySend[static_cast<std::size_t>(slice)].store(std::clamp(amount, 0.0f, 1.0f));
        }
    }

    float getSliceDelaySend(int slice) const {
        return (slice >= 0 && slice < maxSlices)
                   ? sliceDelaySend[static_cast<std::size_t>(slice)].load()
                   : 0.0f;
    }

    void setSliceReverbSend(int slice, float amount) {
        if (slice >= 0 && slice < maxSlices) {
            sliceReverbSend[static_cast<std::size_t>(slice)].store(std::clamp(amount, 0.0f, 1.0f));
        }
    }

    float getSliceReverbSend(int slice) const {
        return (slice >= 0 && slice < maxSlices)
                   ? sliceReverbSend[static_cast<std::size_t>(slice)].load()
                   : 0.0f;
    }

    int getRepeatCount() const noexcept { return repeatCount.load(std::memory_order_relaxed); }
    int getArpCount() const noexcept { return arpCount.load(std::memory_order_relaxed); }

    // 16th-note length after swing: even steps shorten, odd steps lengthen, and
    // the pair still spans two straight steps (MPC swing feel).
    static double stepDuration(double straightStep, int stepIndex, float swingPercent) noexcept {
        const auto amount =
            static_cast<double>(std::clamp((swingPercent - 50.0f) / 50.0f, 0.0f, 0.5f));
        return straightStep * (1.0 + ((stepIndex % 2) != 0 ? amount : -amount));
    }

    // Tempo-locked warp ratio: source tempo / project tempo.
    static double warpRatio(double projectBpm, double sourceBpm) noexcept {
        return std::clamp(sourceBpm / std::max(20.0, projectBpm), 0.25, 4.0);
    }

    // Clock actually driving the sequencer/arp/repeat.
    static float effectiveBpm(const Settings& s) noexcept {
        return (s.syncToHost && s.hostBpm > 1.0f) ? s.hostBpm : std::max(30.0f, s.bpm);
    }

    // Quantise a note to the nearest degree of the selected scale.
    static int quantizeNote(int note, int scaleType) noexcept {
        if (scaleType <= 0) return note;

        static constexpr int scales[5][7] = {
            {0, 2, 4, 5, 7, 9, 11},   // major
            {0, 2, 3, 5, 7, 8, 10},   // natural minor
            {0, 2, 4, 7, 9, -1, -1},  // major pentatonic
            {0, 2, 3, 5, 7, 9, 10},   // dorian
            {0, 2, 3, 5, 7, 8, 11}    // harmonic minor
        };

        const int idx = std::clamp(scaleType - 1, 0, 4);
        const int pc = ((note % 12) + 12) % 12;
        int chosen = pc;

        for (int d = 0; d < 7; ++d) {
            const int up = (pc + d) % 12;
            const int down = ((pc - d) % 12 + 12) % 12;
            bool upOk = false, downOk = false;

            for (int k = 0; k < 7; ++k) {
                if (scales[idx][k] < 0) continue;
                if (scales[idx][k] == up) upOk = true;
                if (scales[idx][k] == down) downOk = true;
            }

            if (upOk) {
                chosen = up;
                break;
            }
            if (downOk) {
                chosen = down;
                break;
            }
        }

        int delta = chosen - pc;
        if (delta > 6) delta -= 12;
        if (delta < -6) delta += 12;
        return std::clamp(note + delta, 0, 127);
    }

    // --------------------------------------------------------------- midi
    void handleEvents(std::span<const opk::Event> events, const Settings& s) {
        for (const opk::Event& event : events) {
            switch (event.type) {
                case opk::EventType::NoteOn:
                    if (event.value <= 0.0f) noteOff(event.note);
                    else noteOn(event.note, event.value, s);
                    break;
                case opk::EventType::NoteOff:
                    noteOff(event.note);
                    break;
                case opk::EventType::Midi:
                    if ((event.midi[0] & 0xF0u) == 0xB0u &&
                        (event.midi[1] == 123 || event.midi[1] == 120)) {
                        allNotesOff();
                    }
                    break;
                default:
                    break;
            }
        }
    }

    void triggerPad(int pad, float velocity, const Settings& s) {
        noteOn(36 + std::clamp(pad, 0, maxSlices - 1), velocity, s);
    }

    void noteOn(int note, float velocity, const Settings& s) {
        if (note >= 0 && note < 128) {
            held[static_cast<std::size_t>(note)] = true;
            repeatNote = note;
            repeatVelocity = velocity;
        }
        startVoice(note, velocity, s);
    }

    void noteOff(int note) {
        if (note >= 0 && note < 128) held[static_cast<std::size_t>(note)] = false;
        releaseVoice(note);
        if (arpActiveNote == note) arpActiveNote = -1;
    }

    void allNotesOff() {
        for (auto& v : voices) v.active = false;
        held.fill(false);
        arpActiveNote = -1;
        arpGateRemain = -1;
    }

    // ------------------------------------------------------ capture/resample
    // Records the plugin output (MPC resample). The audio thread appends into
    // a preallocated ring; finishCapture publishes it as the primary sample.
    void beginCapture() noexcept {
        captureWrite.store(0);
        captureActive.store(true, std::memory_order_release);
    }

    bool isCapturing() const noexcept { return captureActive.load(std::memory_order_acquire); }

    void feedCapture(const float* const* channels, int numChannels, int numSamples) noexcept {
        if (!captureActive.load(std::memory_order_relaxed)) return;

        std::unique_lock<std::mutex> lock(captureLock, std::try_to_lock);
        if (!lock.owns_lock()) return;

        const int cap = captureBuffer.getNumSamples();
        const int w = captureWrite.load(std::memory_order_relaxed);
        const int avail = cap - w;

        if (avail <= 0) {
            captureActive.store(false);
            return;
        }
        if (numSamples <= 0 || channels == nullptr) return;

        const int n = std::min(numSamples, avail);
        const int nch = std::max(1, numChannels);

        for (int ch = 0; ch < 2; ++ch) {
            const float* source = channels[std::min(ch, nch - 1)];
            float* dest = captureBuffer.getWritePointer(ch);
            if (source != nullptr && dest != nullptr) {
                std::copy_n(source, n, dest + w);
            }
        }

        captureWrite.store(w + n, std::memory_order_release);
    }

    bool finishCapture(float sensitivity, int wanted, int mode, int gridDivisions) {
        if (!captureActive.exchange(false)) return false;

        const std::lock_guard<std::mutex> lock(captureLock);
        const int len = captureWrite.load();
        if (len < 64) return false;

        auto buffer = std::make_shared<AudioBuffer>(2, len);
        for (int ch = 0; ch < 2; ++ch) {
            buffer->copyFrom(ch, 0, captureBuffer, ch, 0, len);
        }

        // Normalise to -1 dBFS so a quiet resample still triggers audibly.
        const float peak = buffer->getMagnitude(0, len);
        if (peak > 1.0e-6f) buffer->applyGain(csdsp::dbToGain(-1.0f) / peak);

        {
            const std::lock_guard<std::mutex> dataGuard(dataLock);
            retireLocked(zones[0].buffer);
            zones[0].buffer = buffer;
            zones[0].file.clear();
            zones[0].rate = sampleRate;
            sampleGeneration.fetch_add(1, std::memory_order_release);
        }

        captureWrite.store(0);
        reslice(sensitivity, wanted, mode, gridDivisions);
        return true;
    }

    // -------------------------------------------------------------- audio
    void process(float* const* channels, int numChannels, int numSamples,
                 std::span<const opk::Event> events, const Settings& s) {
        if (channels == nullptr || numChannels <= 0) return;

        for (int ch = 0; ch < numChannels; ++ch) {
            if (channels[ch] != nullptr) std::fill_n(channels[ch], numSamples, 0.0f);
        }

        handleEvents(events, s);

        const int n = numSamples;
        if (n <= 0) return;

        currentChopMode.store(s.chopMode);
        currentGridCount.store(std::clamp(s.gridDivisions, 1, maxSlices));

        if (s.seqPlaying) advanceSequencer(n, s);
        else seqAccum = 0.0;

        advanceNoteRepeat(n, s);
        advanceArp(n, s);

        for (int offset = 0; offset < n; offset += maxChunk) {
            renderChunk(channels, numChannels, offset, std::min(maxChunk, n - offset), s);
        }

        applyMasterFx(channels, numChannels, n, s);
    }

    // Message thread: frees retired sample buffers no voice can still hold.
    void pruneRetired() const {
        const std::lock_guard<std::mutex> lock(dataLock);
        auto it = retiredSamples.begin();
        while (it != retiredSamples.end()) {
            if (it->use_count() == 1) it = retiredSamples.erase(it);
            else ++it;
        }
    }

  private:
    struct Voice {
        bool active{false};
        bool quick{false};
        int note{-1};
        int choke{0};
        int startSample{0}, endSample{0};
        double maxRead{0.0};
        double readPos{0.0};
        double grainStart[2]{}, grainLocal[2]{};
        double grainLen{1024.0};
        bool reversed{false};
        float velocity{1.0f};
        float env{0.0f};
        int stage{0};
        float stageTime{0.0f};
        float delaySend{0.0f}, reverbSend{0.0f};
        double srcRate{48000.0};
        double pitchScale{1.0};
        float zoneGain{1.0f};
        csdsp::BitCrusher crusher;
        std::shared_ptr<AudioBuffer> src;
    };

    int readZoneInt(int index, int field) const {
        if (index < 0 || index >= maxZones) return 0;
        const std::lock_guard<std::mutex> lock(dataLock);
        const auto& z = zones[static_cast<std::size_t>(index)];
        switch (field) {
            case 0: return z.keyLo;
            case 1: return z.keyHi;
            case 2: return z.velLo;
            case 3: return z.velHi;
            case 4: return z.rrGroup;
            default: return z.rootNote;
        }
    }

    // Manual markers -> sorted slice starts (always includes sample 0).
    int buildManualSlices(int total, int* dst) const {
        const int count = manualCount.load();
        if (count <= 0 || total <= 0) return 0;

        float fracs[maxSlices];
        int n = 0;
        fracs[n++] = 0.0f;

        for (int i = 0; i < count && n < maxSlices; ++i) {
            const float f = std::clamp(manualFrac[static_cast<std::size_t>(i)].load(), 0.0f, 1.0f);
            if (f > 0.0001f) fracs[n++] = f;
        }

        std::sort(fracs, fracs + n);

        int out = 0;
        for (int i = 0; i < n; ++i) {
            const int pos = std::clamp(static_cast<int>(fracs[i] * static_cast<float>(total)), 0,
                                       total - 1);
            if (out == 0 || pos > dst[out - 1]) dst[out++] = pos;
        }

        return out;
    }

    void releaseVoice(int note) {
        for (auto& v : voices) {
            if (v.active && v.note == note && v.stage < 3) v.stage = 3;
        }
    }

    // Zone selection: key range, velocity range, then round robin per group.
    // Called from the audio thread with dataLock held.
    void launchVoice(int zoneIndex, int note, float velocity, const Settings& s) {
        auto& z = zones[static_cast<std::size_t>(zoneIndex)];
        if (z.buffer == nullptr) return;

        const int localCount = std::max(1, z.sliceCount);
        int sliceIndex = 0;
        int start = z.sliceStart[0];
        int end = z.buffer->getNumSamples();
        double pitchScale = 1.0;

        if (z.rootNote >= 0) {
            pitchScale = std::pow(2.0, static_cast<double>(note - z.rootNote) / 12.0);
            sliceIndex = 0;
            end = localCount > 1 ? z.sliceStart[1] : z.buffer->getNumSamples();
        } else {
            const int mapped = quantizeNote(note, s.scaleType);
            const int rel = mapped - 36;
            sliceIndex = ((rel % localCount) + localCount) % localCount;
            start = z.sliceStart[sliceIndex];
            end = (sliceIndex + 1 < localCount) ? z.sliceStart[sliceIndex + 1]
                                                : z.buffer->getNumSamples();
        }

        if (end - start < 8) return;

        int group = getSliceMuteGroup(sliceIndex);
        if (group <= 0) group = s.choke;

        if (group > 0) {
            for (auto& v : voices) {
                if (v.active && v.choke == group && !v.quick) {
                    v.stage = 3;
                    v.quick = true;
                }
            }
        }

        Voice* slot = nullptr;
        for (auto& v : voices) {
            if (!v.active) {
                slot = &v;
                break;
            }
        }
        if (slot == nullptr) slot = &voices[0];

        auto& v = *slot;
        v = Voice();
        v.active = true;
        v.note = note;
        v.choke = group;
        v.startSample = start;
        v.endSample = end;
        v.maxRead = static_cast<double>(end - start);
        v.reversed = s.reverse;
        v.velocity = velocity;
        v.src = z.buffer;
        v.srcRate = z.rate > 0.0 ? z.rate : sampleRate;
        v.pitchScale = pitchScale;
        v.zoneGain = z.gain;
        v.delaySend = getSliceDelaySend(sliceIndex);
        v.reverbSend = getSliceReverbSend(sliceIndex);
        v.grainLen = std::max(64.0, 0.045 * v.srcRate);
        v.grainLocal[1] = v.grainLen * 0.5;
        v.crusher.set(s.bits, 1.0f);

        zoneHits[static_cast<std::size_t>(zoneIndex)].fetch_add(1, std::memory_order_relaxed);
    }

    void startVoice(int note, float velocity, const Settings& s) {
        const int vnote = std::clamp(note, 0, 127);
        const int vel127 =
            std::clamp(static_cast<int>(std::lround(std::clamp(velocity, 0.0f, 1.0f) * 127.0f)), 1,
                       127);

        // The audio thread never waits for a sample load: try-lock and drop
        // the note if the message thread is mid-load.
        std::unique_lock<std::mutex> lock(dataLock, std::try_to_lock);
        if (!lock.owns_lock()) return;

        bool anyLoaded = false;
        for (auto& z : zones) {
            if (z.buffer != nullptr) {
                anyLoaded = true;
                break;
            }
        }
        if (!anyLoaded) return; // no sample: a sampler is silent

        bool taken[maxZones]{};

        for (int i = 0; i < maxZones; ++i) {
            if (taken[i]) continue;

            const auto& z = zones[static_cast<std::size_t>(i)];
            if (z.buffer == nullptr || vnote < z.keyLo || vnote > z.keyHi || vel127 < z.velLo ||
                vel127 > z.velHi) {
                taken[i] = true;
                continue;
            }

            if (z.rrGroup > 0) {
                int members[maxZones]{};
                int mc = 0;

                for (int j = i; j < maxZones; ++j) {
                    if (taken[j]) continue;
                    const auto& zj = zones[static_cast<std::size_t>(j)];
                    if (zj.buffer != nullptr && zj.rrGroup == z.rrGroup && vnote >= zj.keyLo &&
                        vnote <= zj.keyHi && vel127 >= zj.velLo && vel127 <= zj.velHi) {
                        members[mc++] = j;
                    }
                }

                const int pick =
                    members[rrCounter[static_cast<std::size_t>(z.rrGroup)] % std::max(1, mc)];
                ++rrCounter[static_cast<std::size_t>(z.rrGroup)];
                for (int k = 0; k < mc; ++k) taken[members[k]] = true;
                launchVoice(pick, vnote, velocity, s);
            } else {
                taken[i] = true;
                launchVoice(i, vnote, velocity, s);
            }
        }
    }

    float readSource(const Voice& v, double pos) const noexcept {
        if (v.src == nullptr) return 0.0f;
        const double p = v.reversed ? (v.maxRead - 1.0 - pos) : pos;
        if (p < 0.0 || p >= v.maxRead) return 0.0f;

        const int total = v.src->getNumSamples();
        const int i = v.startSample + static_cast<int>(p);
        if (i < 0 || i >= total - 1) return 0.0f;

        const float frac = static_cast<float>(p - std::floor(p));
        const float a = v.src->getSample(0, i);
        const float b = v.src->getSample(0, i + 1);
        return a + frac * (b - a);
    }

    float renderVoice(Voice& v, const Settings& s, double pitchRatio, double stretch) {
        const float dt = 1.0f / static_cast<float>(sampleRate);

        const double srcRate = v.srcRate > 0.0 ? v.srcRate : sampleRate;
        const double rate = pitchRatio * v.pitchScale * (srcRate / sampleRate);

        float sample = 0.0f;

        if (stretch > 1.002 || stretch < 0.998) {
            for (int g = 0; g < 2; ++g) {
                v.grainLocal[g] += rate;
                if (v.grainLocal[g] >= v.grainLen) {
                    v.grainLocal[g] -= v.grainLen;
                    v.grainStart[g] = std::max(0.0, v.readPos - v.grainLen);
                }

                const double pos = v.grainStart[g] + v.grainLocal[g];
                const float w =
                    0.5f - 0.5f * std::cos(static_cast<float>(kTwoPi * v.grainLocal[g] / v.grainLen));
                sample += readSource(v, pos) * w;
            }

            v.readPos += stretch * (srcRate / sampleRate);
        } else {
            sample = readSource(v, v.readPos);
            v.readPos += rate;
        }

        if (v.readPos >= v.maxRead) {
            v.active = false;
            return 0.0f;
        }

        switch (v.stage) {
            case 0:
                v.env += dt / std::max(0.0005f, s.attack);
                if (v.env >= 1.0f) {
                    v.env = 1.0f;
                    v.stage = 1;
                    v.stageTime = 0.0f;
                }
                break;
            case 1:
                v.stageTime += dt;
                v.env = 1.0f - (1.0f - std::clamp(s.sustain, 0.0f, 1.0f)) *
                                   std::min(1.0f, v.stageTime / std::max(0.001f, s.decay));
                if (v.stageTime >= s.decay) {
                    v.stage = 2;
                    v.env = std::clamp(s.sustain, 0.0f, 1.0f);
                }
                break;
            case 2:
                v.env = std::clamp(s.sustain, 0.0f, 1.0f);
                break;
            case 3:
                v.env -= dt / std::max(0.005f, v.quick ? 0.01f : s.release);
                if (v.env <= 0.0f) {
                    v.env = 0.0f;
                    v.active = false;
                    return 0.0f;
                }
                break;
        }

        sample *= v.env * v.zoneGain;

        if (s.drive > 0.001f || s.bits < 15.9f) {
            sample = csdsp::softClip(sample, csdsp::clamp01(s.drive), csdsp::Drive::tube);
            sample = v.crusher.process(sample);
        }

        return sample;
    }

    void renderChunk(float* const* channels, int numChannels, int offset, int len,
                     const Settings& s) {
        float* outL = channels[0] != nullptr ? channels[0] + offset : nullptr;
        if (outL == nullptr) return;
        float* outR = numChannels > 1 && channels[1] != nullptr ? channels[1] + offset : nullptr;

        const float gainL = std::cos((s.pan + 1.0f) * 0.25f * 3.14159265358979323846f) *
                            s.masterGain * s.gain;
        const float gainR = std::sin((s.pan + 1.0f) * 0.25f * 3.14159265358979323846f) *
                            s.masterGain * s.gain;

        std::fill(sendDelayL, sendDelayL + len, 0.0f);
        std::fill(sendRevL, sendRevL + len, 0.0f);

        // Block-constant pitch/warp terms (pow per sample is not affordable
        // with 24 voices).
        const double pitchRatio = std::pow(2.0, (static_cast<double>(s.pitch) +
                                                static_cast<double>(s.fine) * 0.01) /
                                                   12.0);
        const double stretch =
            s.warpMode > 0 ? warpRatio(effectiveBpm(s), s.srcTempo)
                           : std::clamp(static_cast<double>(s.stretch), 0.25, 4.0);

        for (int i = 0; i < len; ++i) {
            float l = 0.0f, r = 0.0f;

            for (auto& v : voices) {
                if (!v.active) continue;
                const float smp = renderVoice(v, s, pitchRatio, stretch) * v.velocity;
                l += smp * gainL;
                r += smp * gainR;
                sendDelayL[i] += smp * v.delaySend;
                sendRevL[i] += smp * v.reverbSend;
            }

            outL[i] += l;
            if (outR != nullptr) outR[i] += r;
        }

        // Delay send return.
        const float delaySamples =
            std::clamp(s.delayTime * static_cast<float>(sampleRate), 1.0f,
                       static_cast<float>(delaySendLine.size()) - 4.0f);
        const float fb = std::clamp(s.delayFb, 0.0f, 0.9f);

        for (int i = 0; i < len; ++i) {
            const float tap = delaySendLine.readFrac(delaySamples);
            delaySendLine.write(sendDelayL[i] + tap * fb);
            outL[i] += tap;
            if (outR != nullptr) outR[i] += tap;
        }

        // Reverb send return (100% wet on the send bus).
        bool anyReverb = false;
        for (int i = 0; i < len; ++i) {
            if (std::abs(sendRevL[i]) > 1.0e-7f) {
                anyReverb = true;
                break;
            }
        }

        if (anyReverb) {
            std::fill(sendRevR, sendRevR + len, 0.0f);

            csdsp::Reverb::Parameters rp;
            rp.roomSize = 0.7f;
            rp.damping = 0.4f;
            rp.wetLevel = 1.0f;
            rp.dryLevel = 0.0f;
            rp.width = 1.0f;
            reverbSend.setParameters(rp);
            reverbSend.processStereo(sendRevL, sendRevR, len);

            for (int i = 0; i < len; ++i) {
                outL[i] += sendRevL[i];
                if (outR != nullptr) outR[i] += sendRevR[i];
            }
        }
    }

    void advanceSequencer(int numSamples, const Settings& s) {
        // Host-locked mode: follow the playhead grid (16 steps per bar).
        if (s.syncToHost && s.hostPlaying && s.ppq >= 0.0) {
            const int step = (static_cast<int>(std::floor(s.ppq * 4.0))) % numSteps;

            if (step != lastHostStep) {
                lastHostStep = step;
                seqIndex = step;

                if (steps[static_cast<std::size_t>(step)].load()) {
                    const int count = std::max(1, getSliceCount());
                    startVoice(36 + (step % count), getStepVelocity(step), s);
                }
            }

            seqAccum = 0.0;
            return;
        }

        lastHostStep = -1;

        const double straightStep = (60.0 / static_cast<double>(effectiveBpm(s))) * 0.25 * sampleRate;
        seqAccum += static_cast<double>(numSamples);

        for (;;) {
            const int step = seqIndex % numSteps;
            const double stepLength = stepDuration(straightStep, step, s.swing);

            if (seqAccum < stepLength) break;

            seqAccum -= stepLength;

            if (steps[static_cast<std::size_t>(step)].load()) {
                const int count = std::max(1, getSliceCount());
                startVoice(36 + (step % count), getStepVelocity(step), s);
            }

            seqIndex = (seqIndex + 1) % numSteps;
        }
    }

    // Internal-clock note repeat while a pad is held (MPC note repeat).
    void advanceNoteRepeat(int numSamples, const Settings& s) {
        if (!s.noteRepeat || repeatNote < 0 ||
            !held[static_cast<std::size_t>(std::clamp(repeatNote, 0, 127))]) {
            repeatAccum = 0.0;
            return;
        }

        const double perBeat = 60.0 / static_cast<double>(effectiveBpm(s));
        const double interval =
            std::max(1.0, perBeat / std::max(1.0f, s.repeatRate) * sampleRate);
        repeatAccum += static_cast<double>(numSamples);

        while (repeatAccum >= interval) {
            repeatAccum -= interval;
            startVoice(repeatNote, repeatVelocity, s);
            repeatCount.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // Arpeggiator over held notes (MPC arp): up / down / up-down / random,
    // rate in steps per beat, octave range, per-step gate.
    void advanceArp(int numSamples, const Settings& s) {
        if (!s.arpOn) {
            arpAccum = 0.0;
            arpGateRemain = -1;
            return;
        }

        if (arpGateRemain >= 0) {
            arpGateRemain -= numSamples;
            if (arpGateRemain < 0 && arpActiveNote >= 0) {
                // Gate off must not clear the held state, or the arp stops
                // itself after the first step.
                releaseVoice(arpActiveNote);
                arpActiveNote = -1;
            }
        }

        int notes[maxArpHeld]{};
        int count = 0;

        for (int n = 0; n < 128 && count < maxArpHeld; ++n) {
            if (held[static_cast<std::size_t>(n)]) notes[count++] = n;
        }

        if (count == 0) {
            arpAccum = 0.0;
            arpStep = 0;
            arpDir = 1;
            return;
        }

        const double perBeat = 60.0 / static_cast<double>(effectiveBpm(s));
        const double interval =
            std::max(1.0, perBeat / std::max(1.0f, s.arpRate) * sampleRate);
        arpAccum += static_cast<double>(numSamples);

        while (arpAccum >= interval) {
            arpAccum -= interval;

            switch (s.arpMode) {
                case 1: // down
                    arpStep = (arpStep - 1 + count) % count;
                    break;
                case 2: // up-down
                    arpStep += arpDir;
                    if (arpStep >= count) {
                        arpStep = std::max(0, count - 2);
                        arpDir = -1;
                    } else if (arpStep < 0) {
                        arpStep = std::min(count - 1, 1);
                        arpDir = 1;
                    }
                    break;
                case 3: // random
                    arpStep = arpRandom.nextInt(count);
                    break;
                default: // up
                    arpStep = (arpStep + 1) % count;
                    break;
            }

            const int octaves = std::clamp(s.arpOctaves, 1, 4);
            int note = notes[std::clamp(arpStep, 0, count - 1)] + 12 * arpOctave;
            if (note > 127) note = notes[std::clamp(arpStep, 0, count - 1)];
            arpOctave = (arpOctave + 1) % octaves;

            startVoice(note, 0.9f, s);
            arpCount.fetch_add(1, std::memory_order_relaxed);

            if (s.arpGate < 0.999f) {
                arpActiveNote = note;
                arpGateRemain =
                    static_cast<int>(interval * std::clamp(s.arpGate, 0.05f, 1.0f));
            }
        }
    }

    void applyMasterFx(float* const* channels, int numChannels, int n, const Settings& s) {
        if (n <= 0) return;

        const int nch = std::min(2, numChannels);

        if (s.lofi) {
            for (int c = 0; c < nch; ++c) {
                if (channels[c] == nullptr) continue;
                crusher[c].set(s.lofiBits, static_cast<float>(std::max(1, s.lofiRate)));
                float* d = channels[c];
                for (int i = 0; i < n; ++i) {
                    d[i] = crusher[c].process(csdsp::softClip(d[i], 0.25f, csdsp::Drive::tube));
                }
            }
        }

        if (s.filterType > 0 && s.cutoff < 19500.0f) {
            for (int c = 0; c < nch; ++c) {
                if (channels[c] == nullptr) continue;
                tone[c].set(static_cast<csdsp::Biquad::Type>(s.filterType - 1), sampleRate,
                            s.cutoff, std::max(0.1f, s.resonance));
                float* d = channels[c];
                for (int i = 0; i < n; ++i) d[i] = tone[c].process(d[i]);
            }
        }

        if (s.delayMix > 0.001f) {
            const float delaySamples =
                std::clamp(s.delayTime * static_cast<float>(sampleRate), 1.0f,
                           static_cast<float>(delayLine.size()) - 4.0f);
            const float mix = csdsp::clamp01(s.delayMix);
            const float fb = std::clamp(s.delayFb, 0.0f, 0.9f);
            float* l = channels[0];
            float* r = nch > 1 ? channels[1] : nullptr;

            for (int i = 0; i < n; ++i) {
                const float dry = l[i];
                const float tap = delayLine.readFrac(delaySamples);
                delayLine.write(dry + tap * fb);
                l[i] = dry * (1.0f - mix) + tap * mix;
                if (r != nullptr) r[i] = r[i] * (1.0f - mix) + tap * mix;
            }
        }

        if (s.reverbMix > 0.001f) {
            csdsp::Reverb::Parameters rp;
            rp.roomSize = 0.62f;
            rp.damping = 0.45f;
            rp.wetLevel = csdsp::clamp01(s.reverbMix) * 0.6f;
            rp.dryLevel = 1.0f - csdsp::clamp01(s.reverbMix) * 0.35f;
            rp.width = 1.0f;
            reverb.setParameters(rp);

            if (nch > 1 && channels[1] != nullptr) {
                reverb.processStereo(channels[0], channels[1], n);
            } else {
                reverb.processMono(channels[0], n);
            }
        }
    }

    // Keeps a replaced sample alive until the message thread can free it; the
    // audio thread only drops its own reference.
    void retireLocked(std::shared_ptr<AudioBuffer>& buffer) {
        if (buffer != nullptr) retiredSamples.push_back(std::move(buffer));
        buffer.reset();
    }

    double sampleRate{0.0}; // set by prepare()

    mutable std::mutex dataLock;
    Zone zones[maxZones]{};

    mutable std::vector<std::shared_ptr<AudioBuffer>> retiredSamples; // guarded by dataLock
    std::atomic<std::uint32_t> sampleGeneration{0};
    std::atomic<int> sliceCount0{0};

    Voice voices[maxVoices];
    std::array<std::atomic<bool>, numSteps> steps;
    std::array<std::atomic<float>, numSteps> stepVel{};
    std::array<std::atomic<int>, maxSlices> sliceGroup{};
    std::array<std::atomic<float>, maxSlices> sliceDelaySend{};
    std::array<std::atomic<float>, maxSlices> sliceReverbSend{};
    std::array<std::atomic<float>, maxSlices> manualFrac{};
    std::atomic<int> manualCount{0};
    std::atomic<int> currentChopMode{0};
    std::atomic<int> currentGridCount{8};
    std::array<std::atomic<int>, maxZones> zoneHits{};
    std::array<bool, 128> held{};
    int repeatNote{-1};
    float repeatVelocity{0.9f};
    double repeatAccum{0.0};
    std::atomic<int> repeatCount{0};
    std::atomic<int> arpCount{0};
    int rrCounter[9]{};

    // Arp state.
    double arpAccum{0.0};
    int arpStep{0};
    int arpDir{1};
    int arpOctave{0};
    int arpGateRemain{-1};
    int arpActiveNote{-1};
    Rng arpRandom{};

    // Resampling capture.
    AudioBuffer captureBuffer;
    mutable std::mutex captureLock;
    std::atomic<int> captureWrite{0};
    std::atomic<bool> captureActive{false};

    // Send buses (fixed chunk size; process() splits long host blocks).
    float sendDelayL[maxChunk]{};
    float sendRevL[maxChunk]{};
    float sendRevR[maxChunk]{};
    csdsp::DelayLine delaySendLine;
    csdsp::Reverb reverbSend;

    csdsp::BitCrusher crusher[2];
    csdsp::Biquad tone[2];
    csdsp::DelayLine delayLine;
    csdsp::Reverb reverb;

    int seqIndex{0};
    int lastHostStep{-1};
    double seqAccum{0.0};
};

} // namespace chopstation
