#pragma once

// Sample racks for the Mellotron port. Message thread only.
//
// JUCE-free re-expression of the rack model in
// `E:\VST PLUGINS\Mellotron\plugin\src\MellotronEngine.{h,cpp}`:
//   juce::File / AudioFormatReader -> std::filesystem + WavFile.h
//   juce::String                  -> std::string
//   std::vector<SampleZone> x3    -> one shared zone list per rack
//
// The original pushed every decoded sample into tracks A, B and C
// identically; keeping one zone list and letting all three tracks read it
// reproduces the output with a third of the memory.
//
// An immutable Rack is published to the audio thread as a shared_ptr: the
// message thread swaps the pointer under an atomic, the audio thread only
// dereferences it, and the previous set is reclaimed after a grace period
// (see MellotronPlugin). No locks or frees happen on the audio thread.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "WavFile.h"

namespace mellotron {

inline constexpr int kRackCount = 10;

// Names from MellotronAudioProcessor::createLayout()'s rack choice list.
inline constexpr std::array<const char*, kRackCount> kRackNames = {
    "MK2 Violins", "Cello", "MK2 Flute", "Choir",      "M300 Brass",
    "MK2 Brass",   "String Section", "Woodwinds", "M300A", "M300B",
};

struct SampleZone {
    int rootNote = 60;
    std::vector<float> data; // mono
    double sourceRate = 44100.0;
};

struct Rack {
    std::string name;
    std::vector<SampleZone> zones; // sorted by rootNote
    bool loaded = false;
};

using RackPtr = std::shared_ptr<const Rack>;

struct RackSet {
    std::array<RackPtr, kRackCount> racks{};

    bool loaded(int index) const noexcept {
        return index >= 0 && index < kRackCount && racks[static_cast<std::size_t>(index)] &&
               racks[static_cast<std::size_t>(index)]->loaded;
    }

    const Rack* rack(int index) const noexcept {
        if (index < 0 || index >= kRackCount) return nullptr;
        return racks[static_cast<std::size_t>(index)].get();
    }

    int loadedCount() const noexcept {
        int count = 0;
        for (int i = 0; i < kRackCount; ++i) {
            if (loaded(i)) ++count;
        }
        return count;
    }

    int sampleCount() const noexcept {
        int count = 0;
        for (const RackPtr& rack : racks) {
            if (rack) count += static_cast<int>(rack->zones.size());
        }
        return count;
    }
};

// Port of MellotronEngine::noteFromFileName (and the UI's midiFromName):
// "G2.wav" -> 43, "C#3-3.wav" -> 49, "Bb2.wav" -> 46. Returns -1 when the name
// does not carry a note.
inline int noteFromFileName(const std::string& fileName) {
    std::string base = fileName;
    const std::size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);

    auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!base.empty() && isSpace(static_cast<unsigned char>(base.front()))) base.erase(base.begin());
    while (!base.empty() && isSpace(static_cast<unsigned char>(base.back()))) base.pop_back();
    for (char& c : base) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (base.empty()) return -1;

    struct PitchClass {
        const char* name;
        int value;
    };
    static constexpr PitchClass kPitchClasses[] = {
        {"C", 0},  {"C#", 1}, {"DB", 1}, {"D", 2},  {"D#", 3}, {"EB", 3},
        {"E", 4},  {"F", 5},  {"F#", 6}, {"GB", 6}, {"G", 7},  {"G#", 8},
        {"AB", 8}, {"A", 9},  {"A#", 10}, {"BB", 10}, {"B", 11},
    };

    std::size_t i = 0;
    std::string noteName;
    while (i < base.size()) {
        const char c = base[i];
        if (c == '#' || c == 'B') {
            noteName += c;
            ++i;
        } else if (c >= 'A' && c <= 'G') {
            noteName += c;
            ++i;
        } else {
            break;
        }
    }
    if (noteName.empty()) return -1;

    int sign = 1;
    if (i < base.size() && base[i] == '-') {
        sign = -1;
        ++i;
    }
    std::string octaveDigits;
    while (i < base.size() && std::isdigit(static_cast<unsigned char>(base[i])) != 0) {
        octaveDigits += base[i];
        ++i;
    }
    if (octaveDigits.empty()) return -1;
    const int octave = std::stoi(octaveDigits) * sign;

    int pitchClass = -1;
    for (const PitchClass& candidate : kPitchClasses) {
        if (noteName == candidate.name) {
            pitchClass = candidate.value;
            break;
        }
    }
    if (pitchClass < 0) return -1;

    const int midi = (octave + 1) * 12 + pitchClass; // C4 = 60
    if (midi < 0 || midi > 127) return -1;
    return midi;
}

// Decodes every *.wav in a rack folder whose file name carries a note.
// Returns a Rack with loaded=false when the folder is missing or empty.
inline RackPtr loadRackFolder(const std::filesystem::path& dir, std::string& status) {
    auto rack = std::make_shared<Rack>();
    rack->name = dir.filename().string();

    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
        status = "Mellotron: missing " + dir.string();
        return rack;
    }

    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file()) continue;
        std::string extension = it->path().extension().string();
        for (char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        // The original also read .aif/.aiff through AudioFormatManager; the
        // shipped library is WAV-only and this decoder is WAV-only.
        if (extension == ".wav") files.push_back(it->path());
    }
    // The original used filesystem order; sorting makes the load deterministic.
    std::sort(files.begin(), files.end());

    std::size_t decoded = 0;
    for (const std::filesystem::path& file : files) {
        const int root = noteFromFileName(file.stem().string());
        if (root < 0) continue;
        const LoadedAudio audio = loadWavFile(file);
        if (!audio.ok()) continue;

        SampleZone zone;
        zone.rootNote = root;
        zone.sourceRate = audio.sampleRate;
        zone.data.resize(static_cast<std::size_t>(audio.frames));
        const int channels = audio.channels;
        for (int frame = 0; frame < audio.frames; ++frame) {
            const std::size_t base = static_cast<std::size_t>(frame) * static_cast<std::size_t>(channels);
            const float left = audio.interleaved[base];
            const float right = channels > 1 ? audio.interleaved[base + 1] : left;
            zone.data[static_cast<std::size_t>(frame)] =
                channels > 1 ? 0.5f * (left + right) : left;
        }
        rack->zones.push_back(std::move(zone));
        ++decoded;
    }

    // Stable order for equal root notes: the first file in sorted order wins
    // the nearest-zone tie, exactly like a deterministic version of the
    // original's std::sort by rootNote.
    std::stable_sort(rack->zones.begin(), rack->zones.end(),
                     [](const SampleZone& a, const SampleZone& b) {
                         return a.rootNote < b.rootNote;
                     });
    rack->loaded = decoded > 0;
    status = rack->loaded
                 ? "Loaded " + rack->name + " (" + std::to_string(decoded) + " samples)"
                 : "No samples in " + rack->name;
    return rack;
}

// Sets every rack whose folder exists under `base`, keeping the racks that do
// not have a folder from `previous`.
inline RackSet loadRacksFromBase(const std::filesystem::path& base, const RackSet& previous,
                                 std::string& status) {
    RackSet next = previous;
    int found = 0;
    std::string last;
    for (int i = 0; i < kRackCount; ++i) {
        const std::filesystem::path dir = base / kRackNames[static_cast<std::size_t>(i)];
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec)) continue;
        next.racks[static_cast<std::size_t>(i)] = loadRackFolder(dir, last);
        ++found;
    }
    status = found > 0 ? ("Mellotron: loaded " + std::to_string(next.loadedCount()) +
                          "/" + std::to_string(kRackCount) + " racks from " + base.string())
                       : ("Mellotron: no rack folders in " + base.string());
    return next;
}

// Case-insensitive helper for matching a folder name against the rack names.
inline int rackIndexFromName(const std::string& name) {
    auto lower = [](std::string text) {
        for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    };
    const std::string needle = lower(name);
    for (int i = 0; i < kRackCount; ++i) {
        if (lower(kRackNames[static_cast<std::size_t>(i)]) == needle) return i;
    }
    return -1;
}

} // namespace mellotron
