#pragma once

#include <string>

namespace beathouse
{

/** BeatHouse percussion pad metadata.

    Pad layout from docs/drums/PERCUSSION-MAPPING.md (24 pads, Channels column).
    Used by the GrooveEngine, StepSequencer and DrumSessionPlayer to place
    hits on the percussion VST and route them to the right drum channel.
*/
struct Pad
{
    int index = 0;
    std::string name;
    std::string role;      // e.g. "kick", "snare", "ghost", "clap", "perc"
    const char* channel = ""; // percussion VST channel, e.g. "Drums/Kick"
};

class Pads final
{
public:
    static constexpr int kCount = 24;

    static const Pad& get (int index);                 // 0-based, clamped
    static const Pad* findByRole (const std::string& role); // first match or nullptr
    static const char* roleToChannel (const std::string& role); // "" when unknown
    static bool isDrumRole (const std::string& role);  // kick/snare/hat/tom
};

} // namespace beathouse
