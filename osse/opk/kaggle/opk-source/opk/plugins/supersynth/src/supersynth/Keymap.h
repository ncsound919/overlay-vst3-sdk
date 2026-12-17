#pragma once

// Keymap regions for the ROM players. Same semantics as the original
// Keymap.h, with std::string/std::vector instead of JUCE types.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "Json.h"
#include "Support.h"

namespace ss {

struct KeymapRegion {
    int start = 0;
    int length = 0;
    int rootNote = 60;
    std::string name;             // optional friendly label
    double rate = 1.0;            // optional playback rate multiplier
    int loopStart = -1;           // optional loop bounds (-1 = full region)
    int loopEnd = -1;
};

inline bool loadKeymapFile(const File& file, std::vector<KeymapRegion>& out) {
    if (!file.existsAsFile()) return false;
    std::string text;
    if (!file.loadFileAsString(text)) return false;
    const JsonValue parsed = JsonValue::parse(text);
    if (!parsed.isObject()) return false;

    const JsonValue& regions = parsed.get("regions");
    if (!regions.isArray()) return false;

    std::vector<KeymapRegion> loaded;
    for (const auto& region : regions.items()) {
        if (!region.isObject()) continue;
        KeymapRegion reg;
        reg.start = region.intOr("start", 0);
        reg.length = region.intOr("length", 0);
        reg.rootNote = clampValue(0, 127, region.intOr("rootNote", 60));
        reg.name = region.stringOr("name");
        if (region.has("rate")) reg.rate = clampValue(0.1, 10.0, region.get("rate").toNumber());
        if (region.has("loopStart")) reg.loopStart = region.get("loopStart").toInt();
        if (region.has("loopEnd")) reg.loopEnd = region.get("loopEnd").toInt();
        if (reg.length > 0) loaded.push_back(std::move(reg));
    }

    if (loaded.empty()) return false;
    out = std::move(loaded);
    return true;
}

// Sibling "<stem>.keymap.json" next to a ROM file, if present.
inline File findSiblingKeymapFile(const File& romFile) {
    const File dir = romFile.getParentDirectory();
    const File keymap =
        dir.getChildFile(romFile.getFileNameWithoutExtension() + ".keymap.json");
    return keymap.existsAsFile() ? keymap : File();
}

// Load the keymap adjacent to the ROM; falls back to `fallback` when absent.
inline bool loadSiblingKeymap(const File& romFile, std::vector<KeymapRegion>& out,
                              const std::vector<KeymapRegion>& fallback) {
    const File keymap = findSiblingKeymapFile(romFile);
    if (!keymap.existsAsFile()) {
        out = fallback;
        return false;
    }
    if (!loadKeymapFile(keymap, out)) {
        out = fallback;
        return !out.empty();
    }
    return true;
}

// Evenly slice a linear ROM into chromatic regions.
inline void buildUniformRegions(std::vector<KeymapRegion>& out, int totalSamples,
                                int chunkSamples, int startNote) {
    out.clear();
    if (totalSamples <= 0 || chunkSamples <= 0) return;
    for (int start = 0, note = startNote; start < totalSamples; start += chunkSamples, ++note) {
        const int len = std::min(chunkSamples, totalSamples - start);
        if (len <= 0) break;
        KeymapRegion region;
        region.start = start;
        region.length = len;
        region.rootNote = clampValue(0, 127, note);
        out.push_back(std::move(region));
    }
}

// Region nearest in pitch to a MIDI note (manual-transpose aware).
inline int findRegionIn(const std::vector<KeymapRegion>& regions, int note) {
    if (regions.empty()) return -1;
    int best = 0;
    int bestDist = std::abs(regions[0].rootNote - note);
    for (std::size_t i = 1; i < regions.size(); ++i) {
        const int d = std::abs(regions[i].rootNote - note);
        if (d < bestDist) {
            bestDist = d;
            best = static_cast<int>(i);
        }
    }
    return best;
}

} // namespace ss
