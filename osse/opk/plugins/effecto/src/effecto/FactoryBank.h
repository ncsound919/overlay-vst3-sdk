#pragma once

// Effecto's factory gesture bank, ported from the JUCE plugin's React spec
// (`E:\VST PLUGINS\Effecto\src\bridge\spec.ts`, GESTURES) so the port ships the
// same 24 pads. Lane values are normalised 0..1, exactly as the UI sent them.

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "Engine.h"

namespace effecto {

inline void copyText(char* destination, std::size_t capacity, std::string_view text) {
    if (capacity == 0) return;
    const std::size_t length = std::min(text.size(), capacity - 1);
    std::memcpy(destination, text.data(), length);
    destination[length] = '\0';
}

inline GestureData makeGesture(int slot, const char* name, std::uint32_t modules,
                               float lengthBeats, int release) {
    GestureData g{};
    g.slot = slot;
    copyText(g.name, kNameLen, name);
    g.modules = modules;
    g.lengthBeats = lengthBeats;
    g.release = release;
    return g;
}

inline void addLane(GestureData& g, const char* paramId, int shape,
                    std::initializer_list<LanePoint> points) {
    if (g.laneCount >= kMaxLanes) return;
    Lane& lane = g.lanes[(std::size_t) g.laneCount];
    copyText(lane.paramId, kIdLen, paramId);
    lane.shape = shape;
    for (const LanePoint& point : points) {
        if (lane.pointCount >= kMaxPoints) break;
        lane.points[(std::size_t) lane.pointCount++] = point;
    }
    if (lane.pointCount > 0) ++g.laneCount;
}

inline void setGesture(Bank& bank, GestureData gesture) {
    if (gesture.slot < 0 || gesture.slot >= kSlots) return;
    bank.gestures[(std::size_t) gesture.slot] = gesture;
    bank.present[(std::size_t) gesture.slot] = true;
}

// Module order of the default chain (the original processor's chainIds).
inline std::vector<std::string> defaultChain() {
    return {"stutter", "glitch", "varispeed", "ring", "filter", "degrade", "drop"};
}

inline Bank makeFactoryBank() {
    Bank bank{};
    const int cut = 0, finish = 1, hold = 2;

    {
        auto g = makeGesture(0, "HALF REPEAT", kModStutter, 2.0f, finish);
        addLane(g, "sdiv", 0, {{0.0f, 0.25f}, {1.0f, 0.25f}});
        addLane(g, "sgate", 0, {{0.0f, 1.0f}, {1.0f, 0.7f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(1, "EIGHTH REPEAT", kModStutter, 1.0f, finish);
        addLane(g, "sdiv", 0, {{0.0f, 0.5f}, {1.0f, 0.5f}});
        addLane(g, "sgate", 0, {{0.0f, 0.9f}, {0.5f, 0.6f}, {1.0f, 0.9f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(2, "TRIPLET ROLL", kModStutter, 1.0f, finish);
        addLane(g, "sfeel", 0, {{0.0f, 0.5f}, {1.0f, 0.5f}});
        addLane(g, "sdiv", 0, {{0.0f, 0.25f}, {0.5f, 0.5f}, {1.0f, 0.75f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(3, "SIXTEENTH FLURRY", kModStutter | kModDrop, 0.5f, cut);
        addLane(g, "sdiv", 0, {{0.0f, 0.75f}, {1.0f, 0.75f}});
        addLane(g, "sgate", 0, {{0.0f, 0.4f}, {1.0f, 1.0f}});
        addLane(g, "dropdepth", 0, {{0.0f, 0.2f}, {1.0f, 0.5f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(4, "DOTTED PUSH", kModStutter, 3.0f, hold);
        addLane(g, "sfeel", 0, {{0.0f, 1.0f}, {1.0f, 1.0f}});
        addLane(g, "sdiv", 0, {{0.0f, 0.5f}, {1.0f, 0.5f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(5, "GATE CHOP", kModStutter | kModFilter, 2.0f, finish);
        addLane(g, "sgate", 0,
                {{0.0f, 0.2f}, {0.34f, 1.0f}, {0.67f, 0.2f}, {1.0f, 1.0f}});
        addLane(g, "cutoff", 0, {{0.0f, 0.6f}, {1.0f, 0.35f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(6, "TAPE STOP", kModVarispeed, 4.0f, cut);
        addLane(g, "vrate", 0, {{0.0f, 0.5f}, {1.0f, 0.0f, 2.0f}});
        addLane(g, "vmix", 0, {{0.0f, 0.0f}, {1.0f, 1.0f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(7, "SPIN UP", kModVarispeed, 4.0f, finish);
        addLane(g, "vrate", 0, {{0.0f, 0.0f}, {1.0f, 0.6f, 0.6f}});
        addLane(g, "vcurve", 0, {{0.0f, 0.8f}, {1.0f, 0.2f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(8, "HALF SPEED", kModVarispeed | kModDrop, 4.0f, hold);
        addLane(g, "vrate", 0, {{0.0f, 0.5f}, {1.0f, 0.23f}});
        addLane(g, "dropdepth", 0, {{0.0f, 0.5f}, {1.0f, 0.5f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(9, "DOUBLE SPEED", kModVarispeed, 2.0f, cut);
        addLane(g, "vrate", 0, {{0.0f, 0.5f}, {1.0f, 1.0f}});
        addLane(g, "vcurve", 0, {{0.0f, 0.2f}, {1.0f, 0.6f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(10, "SLICE SHUFFLE", kModGlitch, 2.0f, finish);
        addLane(g, "gchop", 0, {{0.0f, 0.9f}, {1.0f, 0.6f}});
        addLane(g, "gskip", 0, {{0.0f, 0.4f}, {1.0f, 0.2f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(11, "SKIP STEP", kModGlitch, 1.0f, finish);
        addLane(g, "gskip", 0, {{0.0f, 0.0f}, {1.0f, 0.8f}});
        addLane(g, "gchop", 0, {{0.0f, 0.3f}, {1.0f, 0.3f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(12, "REVERSE TAPE", kModGlitch | kModStutter, 2.0f, hold);
        addLane(g, "grev", 0, {{0.0f, 1.0f}, {1.0f, 1.0f}});
        addLane(g, "srev", 0, {{0.0f, 1.0f}, {1.0f, 1.0f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(13, "FREEZE HOLD", kModGlitch, 4.0f, hold);
        addLane(g, "gchop", 0, {{0.0f, 1.0f}, {1.0f, 1.0f}});
        addLane(g, "gskip", 0, {{0.0f, 0.0f}, {1.0f, 0.0f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(14, "COMB TUNE", kModRing, 2.0f, hold);
        addLane(g, "rfreq", 0, {{0.0f, 0.3f}, {0.5f, 0.8f}, {1.0f, 0.45f}});
        addLane(g, "rres", 0, {{0.0f, 0.4f}, {1.0f, 0.7f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(15, "RING SWEEP", kModRing, 3.0f, finish);
        addLane(g, "rfreq", 0, {{0.0f, 0.1f}, {1.0f, 0.9f, 1.6f}});
        addLane(g, "rfm", 0, {{0.0f, 0.2f}, {1.0f, 0.6f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(16, "FM GROWL", kModRing, 2.0f, hold);
        addLane(g, "rfm", 0, {{0.0f, 0.9f}, {1.0f, 0.9f}});
        addLane(g, "rfreq", 0, {{0.0f, 0.1f}, {1.0f, 0.2f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(17, "METAL RESONANCE", kModRing, 2.0f, cut);
        addLane(g, "rres", 0, {{0.0f, 0.5f}, {1.0f, 0.95f}});
        addLane(g, "rfreq", 0, {{0.0f, 0.55f}, {1.0f, 0.55f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(18, "FILTER CLOSE", kModFilter, 2.0f, finish);
        addLane(g, "cutoff", 0, {{0.0f, 0.8f}, {1.0f, 0.1f, 2.0f}});
        addLane(g, "resonance", 0, {{0.0f, 0.85f}, {1.0f, 0.4f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(19, "FILTER OPEN", kModFilter, 2.0f, finish);
        addLane(g, "cutoff", 0, {{0.0f, 0.1f}, {1.0f, 0.9f, 0.7f}});
        addLane(g, "drive", 0, {{0.0f, 0.2f}, {1.0f, 0.4f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(20, "NOTCH SWEEP", kModFilter, 4.0f, hold);
        addLane(g, "cutoff", 0, {{0.0f, 0.2f}, {0.5f, 0.8f}, {1.0f, 0.2f}});
        addLane(g, "resonance", 0, {{0.0f, 0.7f}, {1.0f, 0.7f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(21, "DRIVE PUSH", kModFilter | kModDegrade, 2.0f, cut);
        addLane(g, "drive", 0, {{0.0f, 0.0f}, {1.0f, 1.0f}});
        addLane(g, "noise", 0, {{0.0f, 0.1f}, {1.0f, 0.3f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(22, "BIT CRUSH", kModDegrade | kModDrop, 1.0f, finish);
        addLane(g, "bits", 0, {{0.0f, 1.0f}, {1.0f, 0.3f}});
        addLane(g, "rate", 0, {{0.0f, 1.0f}, {1.0f, 0.6f}});
        addLane(g, "noise", 0, {{0.0f, 0.0f}, {1.0f, 0.2f}});
        setGesture(bank, g);
    }
    {
        auto g = makeGesture(23, "CRACKLE BED", kModDegrade, 4.0f, hold);
        addLane(g, "noise", 0, {{0.0f, 0.5f}, {1.0f, 0.8f}});
        addLane(g, "bits", 0, {{0.0f, 0.8f}, {1.0f, 0.5f}});
        addLane(g, "rate", 0, {{0.0f, 0.7f}, {1.0f, 0.4f}});
        setGesture(bank, g);
    }

    return bank;
}

} // namespace effecto
