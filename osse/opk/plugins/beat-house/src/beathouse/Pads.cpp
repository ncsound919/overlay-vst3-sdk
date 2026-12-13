#include "Pads.h"

namespace beathouse
{

namespace
{
// Pad table from docs/drums/PERCUSSION-MAPPING.md (Pads 1-24).
struct PadDef
{
    const char* name;
    const char* role;
    const char* channel;
};

constexpr PadDef kPadTable[Pads::kCount] = {
    { "808 Kick",        "kick",  "Drums/Kick" },     // 1
    { "909 Kick",        "kick",  "Drums/Kick Alt" }, // 2
    { "Acoustic Kick",   "kick",  "Drums/Kick Alt" }, // 3
    { "Trap Snare",      "snare", "Drums/Snare" },    // 4
    { "Acoustic Snare",  "snare", "Drums/Snare Alt" },// 5
    { "Ghost Snare",     "ghost", "Drums/Ghost" },    // 6
    { "Clap",            "clap",  "Drums/Clap" },     // 7
    { "Rim",             "perc",  "Drums/Perc" },     // 8
    { "Cowbell",         "perc",  "Drums/Perc" },     // 9
    { "Hat Closed",      "hat c", "Drums/Hat C" },    // 10
    { "Hat Open",        "hat o", "Drums/Hat O" },    // 11
    { "Hat Pedal",       "hat p", "Drums/Hat P" },    // 12
    { "Hat Variant 1",   "hat alt", "Drums/Hat Alt" },// 13
    { "Hat Variant 2",   "hat alt", "Drums/Hat Alt" },// 14
    { "Hat Variant 3",   "hat alt", "Drums/Hat Alt" },// 15
    { "Hat Variant 4",   "hat alt", "Drums/Hat Alt" },// 16
    { "Shaker",          "perc",  "Drums/Perc" },     // 17
    { "Clave",           "perc",  "Drums/Perc" },     // 18
    { "Ride",            "cym",   "Drums/Cym" },      // 19
    { "Crash",           "cym",   "Drums/Cym" },      // 20
    { "Tamb",            "perc",  "Drums/Perc" },     // 21
    { "Toms Low",        "toms",  "Drums/Toms" },     // 22
    { "Toms Mid",        "toms",  "Drums/Toms" },     // 23
    { "Toms High",       "toms",  "Drums/Toms" },     // 24
};

int clampIndex (int index) noexcept
{
    if (index < 0) return 0;
    if (index >= Pads::kCount) return Pads::kCount - 1;
    return index;
}
}

const Pad& Pads::get (int index)
{
    index = clampIndex (index);

    static Pad pad;
    pad.index   = index;
    pad.name    = kPadTable[index].name;
    pad.role    = kPadTable[index].role;
    pad.channel = kPadTable[index].channel;
    return pad;
}

const Pad* Pads::findByRole (const std::string& role)
{
    for (int i = 0; i < kCount; ++i)
        if (kPadTable[i].role == role)
            return &get (i);
    return nullptr;
}

const char* Pads::roleToChannel (const std::string& role)
{
    for (int i = 0; i < kCount; ++i)
        if (kPadTable[i].role == role)
            return kPadTable[i].channel;
    return "";
}

bool Pads::isDrumRole (const std::string& role)
{
    return role == "kick" || role == "snare" || role == "ghost" || role == "toms";
}

} // namespace beathouse
