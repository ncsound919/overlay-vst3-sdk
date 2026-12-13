#pragma once
// Simple WAV drum engine: loads one-shot WAV samples mapped to MIDI notes.
// Designed for vintage drum machine kits (user-supplied WAVs).

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <map>
#include <utility>
#include <vector>

#include "../Engine.h"
#include "../WavFile.h"

namespace ss {

// Case-insensitive natural ordering for file names ("Tom 2" < "Tom 10").
inline int naturalCompare(const std::string& a, const std::string& b) {
    std::size_t i = 0;
    std::size_t j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) &&
            std::isdigit(static_cast<unsigned char>(b[j]))) {
            long long na = 0;
            long long nb = 0;
            while (i < a.size() && std::isdigit(static_cast<unsigned char>(a[i])))
                na = na * 10 + (a[i++] - '0');
            while (j < b.size() && std::isdigit(static_cast<unsigned char>(b[j])))
                nb = nb * 10 + (b[j++] - '0');
            if (na != nb) return na < nb ? -1 : 1;
            continue;
        }
        const int ca = std::tolower(static_cast<unsigned char>(a[i]));
        const int cb = std::tolower(static_cast<unsigned char>(b[j]));
        if (ca != cb) return ca < cb ? -1 : 1;
        ++i;
        ++j;
    }
    return (i < a.size()) ? 1 : ((j < b.size()) ? -1 : 0);
}

inline std::vector<File> findWavFiles(const File& dir, bool recursive) {
    std::vector<File> files;
    std::error_code ec;
    if (!dir.isDirectory()) return files;
    if (recursive) {
        for (std::filesystem::recursive_directory_iterator it(dir.path(), ec), end;
             it != end && !ec; it.increment(ec)) {
            if (!it->is_regular_file()) continue;
            const std::string ext = it->path().extension().string();
            if (ext == ".wav" || ext == ".WAV") files.emplace_back(it->path());
        }
    } else {
        for (std::filesystem::directory_iterator it(dir.path(), ec), end; it != end && !ec;
             it.increment(ec)) {
            if (!it->is_regular_file()) continue;
            const std::string ext = it->path().extension().string();
            if (ext == ".wav" || ext == ".WAV") files.emplace_back(it->path());
        }
    }
    return files;
}

class SampleWavDrumEngine : public Engine {
  public:
    struct Slot {
        String name;
        int midiNote = 36;
        std::vector<float> sample; // mono, normalized float
        double sourceRate = 44100.0;
        bool chokeGroup = false;
        int chokeId = -1;
    };

    explicit SampleWavDrumEngine(String name) : engineName(std::move(name)) {}

    const char* getName() const override { return engineName.toRawUTF8(); }
    void prepare(const EngineContext& ctx) override {
        Engine::prepare(ctx);
        for (auto& v : voices) v = {};
    }
    void handleMidi(const MidiMessage& msg) override {
        if (msg.isNoteOn()) {
            if (msg.getVelocity() == 0) release(msg.getNoteNumber());
            else trigger(msg.getNoteNumber(), msg.getFloatVelocity());
        } else if (msg.isNoteOff()) {
            release(msg.getNoteNumber());
        } else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
            for (auto& v : voices) v.active = false;
        }
    }
    void process(AudioBuffer& buffer, MidiBuffer& midi) override {
        for (const auto& meta : midi) handleMidi(meta.getMessage());
        const int numSamples = buffer.getNumSamples();
        if (numSamples <= 0 || buffer.getNumChannels() <= 0) return;
        auto* outL = buffer.getWritePointer(0);
        auto* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
        const double sr = std::max(8000.0, context.sampleRate);
        const float attackStep = static_cast<float>(1.0 / (0.001 * sr));
        const float releaseStep = static_cast<float>(1.0 / (0.03 * sr));

        for (int s = 0; s < numSamples; ++s) {
            float mix = 0.0f;
            for (auto& v : voices) {
                if (!v.active || v.slotIndex < 0) continue;
                if (v.releasing) {
                    v.env -= releaseStep;
                    if (v.env <= 0.0f) {
                        v.active = false;
                        continue;
                    }
                } else if (v.env < 1.0f) {
                    v.env = std::min(1.0f, v.env + attackStep);
                }
                const auto& smp = slots[static_cast<std::size_t>(v.slotIndex)].sample;
                const int i0 = static_cast<int>(v.pos);
                if (i0 >= static_cast<int>(smp.size()) - 1) {
                    v.active = false;
                    continue;
                }
                const float frac = static_cast<float>(v.pos - static_cast<double>(i0));
                const float s0 = smp[static_cast<std::size_t>(i0)];
                const float s1 = smp[static_cast<std::size_t>(i0) + 1];
                mix += (s0 + (s1 - s0) * frac) * v.gain * v.env;
                v.pos += v.inc;
            }
            outL[s] += mix * 0.7f;
            if (outR) outR[s] += mix * 0.7f;
        }
    }

    String getStatus() const override { return status; }

    bool loadKitFromDir(const File& dir,
                        const std::vector<std::pair<String, int>>& mapping,
                        const std::map<int, int>& chokeGroups = {}) {
        clearSlots();
        if (!dir.isDirectory()) {
            status = engineName + ": missing dir " + dir.getFullPathName();
            return false;
        }
        int loaded = 0;
        const std::vector<File> flat = findWavFiles(dir, false);
        const std::vector<File> recursive = findWavFiles(dir, true);
        for (const auto& m : mapping) {
            const String& needle = m.first;
            const int note = m.second;
            int chokeId = -1;
            const auto it = chokeGroups.find(note);
            if (it != chokeGroups.end()) chokeId = it->second;

            File found;
            for (const auto& f : flat) {
                if (f.getFileName().containsIgnoreCase(needle.str())) {
                    found = f;
                    break;
                }
            }
            if (!found.existsAsFile()) {
                for (const auto& f : recursive) {
                    if (f.getFileName().containsIgnoreCase(needle.str())) {
                        found = f;
                        break;
                    }
                }
            }
            if (found.existsAsFile() && loadWavSlot(found, note, needle, chokeId)) ++loaded;
        }
        status = engineName + ": loaded " + String(loaded) + "/" +
                 String(static_cast<int>(mapping.size())) + " WAV slots from " + dir.getFileName();
        return loaded > 0;
    }

    bool loadAllWavsFromDir(const File& dir, int startNote = 36, int maxSlots = 64) {
        clearSlots();
        if (!dir.isDirectory()) {
            status = engineName + ": missing dir " + dir.getFullPathName();
            return false;
        }
        std::vector<File> files = findWavFiles(dir, true);
        std::sort(files.begin(), files.end(), [](const File& a, const File& b) {
            return naturalCompare(a.getFullPathName().str(), b.getFullPathName().str()) < 0;
        });
        int loaded = 0;
        for (int i = 0; i < static_cast<int>(files.size()) && loaded < maxSlots; ++i) {
            const int note = startNote + loaded;
            if (note > 127) break;
            if (loadWavSlot(files[static_cast<std::size_t>(i)], note,
                            files[static_cast<std::size_t>(i)].getFileNameWithoutExtension(), -1))
                ++loaded;
        }
        status = engineName + ": loaded " + String(loaded) + " WAV slots from " + dir.getFileName();
        return loaded > 0;
    }

    bool loadWavSlot(const File& file, int midiNote, const String& name, int chokeId = -1) {
        WavData wav;
        if (!readWavFile(file, wav) || wav.numFrames <= 0) return false;
        Slot slot;
        slot.name = name.isNotEmpty() ? name : file.getFileNameWithoutExtension();
        slot.midiNote = midiNote;
        slot.sourceRate = wav.sampleRate;
        slot.chokeGroup = chokeId >= 0;
        slot.chokeId = chokeId;
        slot.sample.resize(static_cast<std::size_t>(wav.numFrames));
        for (int i = 0; i < wav.numFrames; ++i)
            slot.sample[static_cast<std::size_t>(i)] = wav.mono(static_cast<std::size_t>(i));

        float peak = 0.0f;
        for (float s : slot.sample) peak = std::max(peak, std::abs(s));
        if (peak > 1e-6f && peak > 1.0f) {
            const float g = 0.99f / peak;
            for (float& s : slot.sample) s *= g;
        }

        slots.push_back(std::move(slot));
        noteToSlot[midiNote] = static_cast<int>(slots.size()) - 1;
        return true;
    }

    void clearSlots() {
        slots.clear();
        noteToSlot.clear();
    }
    int getSlotCount() const { return static_cast<int>(slots.size()); }

  private:
    struct Voice {
        bool active = false;
        int note = 60;
        int slotIndex = -1;
        double pos = 0.0;
        double inc = 1.0;
        float gain = 1.0f;
        float env = 0.0f;
        bool releasing = false;
    };

    static constexpr int kVoices = 16;
    String engineName;
    std::vector<Slot> slots;
    std::map<int, int> noteToSlot;
    std::array<Voice, kVoices> voices{};
    String status;

    int findSlotForNote(int note) const {
        const auto it = noteToSlot.find(note);
        return it != noteToSlot.end() ? it->second : -1;
    }

    void trigger(int note, float vel) {
        const int slotIdx = findSlotForNote(note);
        if (slotIdx < 0 || slotIdx >= static_cast<int>(slots.size())) return;
        const auto& slot = slots[static_cast<std::size_t>(slotIdx)];

        if (slot.chokeId >= 0) {
            for (auto& v : voices) {
                if (!v.active || v.slotIndex < 0) continue;
                const auto& os = slots[static_cast<std::size_t>(v.slotIndex)];
                if (os.chokeId == slot.chokeId && v.slotIndex != slotIdx) v.releasing = true;
            }
        }

        int vi = -1;
        for (int i = 0; i < kVoices; ++i)
            if (!voices[static_cast<std::size_t>(i)].active) {
                vi = i;
                break;
            }
        if (vi < 0) vi = 0;
        auto& v = voices[static_cast<std::size_t>(vi)];
        v.active = true;
        v.releasing = false;
        v.note = note;
        v.slotIndex = slotIdx;
        v.pos = 0.0;
        v.inc = slot.sourceRate / std::max(8000.0, context.sampleRate);
        v.gain = clampValue(0.0f, 1.0f, vel);
        v.env = 0.0f;
    }

    void release(int note) {
        for (auto& v : voices)
            if (v.active && v.note == note) v.releasing = true;
    }
};

} // namespace ss
