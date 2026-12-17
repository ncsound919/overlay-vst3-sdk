#include "smokin/music/performance.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string_view>

namespace smokin::music {
namespace {

constexpr std::array<std::string_view, instrumentPartCount> partNames{
    "keys", "bass", "guitar", "strings", "lead", "pad", "drums", "vocals"};

/// The catalogue, grouped by part. Every entry adapts one signature aspect of
/// an influential player's touch into generic traits; the `influence` text
/// names the tradition, never the player. Traits: timing offset, swing,
/// velocity floor, velocity curve, legato, ghost chance, ornament chance,
/// strum spread, octave drop.
constexpr std::array<PlayerStyle, playerStyleCount> styles{{
    // ---- Keys ----
    {"keys-pocket", "Pocket Comp", "soul/R&B keys behind the beat", InstrumentPart::keys,
     {0.02, 0.1, 0.5, 1.2, 1.0, 0.12, 0.05, 0.0, 0.0}},
    {"keys-gospel", "Gospel Runs", "church gospel keys", InstrumentPart::keys,
     {0.0, 0.35, 0.45, 1.6, 0.95, 0.2, 0.25, 0.0, 0.0}},
    {"keys-sparkle", "Rhodes Sparkle", "bright Rhodes stabs", InstrumentPart::keys,
     {0.0, 0.1, 0.5, 1.3, 0.7, 0.15, 0.2, 0.0, 0.0}},
    {"keys-modal-space", "Modal Space", "space and dynamic contrast in modal jazz piano",
     InstrumentPart::keys, {0.02, 0.2, 0.3, 1.7, 1.1, 0.1, 0.1, 0.0, 0.0}},
    {"keys-impressionist", "Impressionist", "lush rubato jazz piano voicings",
     InstrumentPart::keys, {0.01, 0.25, 0.4, 0.9, 1.3, 0.05, 0.2, 0.0, 0.0}},
    {"keys-neosoul", "Neo Soul Pocket", "warm neo-soul keys behind the beat",
     InstrumentPart::keys, {0.03, 0.15, 0.5, 1.1, 1.05, 0.18, 0.15, 0.0, 0.0}},
    {"keys-modern-jazz", "Modern Jazz", "hip-hop-inflected modern jazz keys",
     InstrumentPart::keys, {0.01, 0.3, 0.45, 1.2, 1.0, 0.12, 0.3, 0.0, 0.0}},
    {"keys-funk", "Funk Stabs", "funk synth stabs", InstrumentPart::keys,
     {0.0, 0.05, 0.5, 1.5, 0.65, 0.1, 0.05, 0.0, 0.0}},

    // ---- Bass ----
    {"bass-pocket", "Pocket Bass", "Motown-style finger bass", InstrumentPart::bass,
     {0.015, 0.0, 0.55, 1.1, 1.05, 0.0, 0.0, 0.0, 0.1}},
    {"bass-slap", "Slap Bass", "funk slap and pop", InstrumentPart::bass,
     {0.0, 0.0, 0.4, 1.5, 0.8, 0.08, 0.0, 0.0, 0.2}},
    {"bass-walk", "Walking Upright", "jazz walking bass", InstrumentPart::bass,
     {0.01, 0.3, 0.5, 0.9, 1.15, 0.0, 0.0, 0.0, 0.05}},
    {"bass-sub", "Sub Slide", "drill sliding sub", InstrumentPart::bass,
     {0.02, 0.0, 0.6, 0.8, 1.3, 0.0, 0.0, 0.0, 0.15}},
    {"bass-lyric", "Singing Fretless", "melodic fretless bass with slides and harmonics",
     InstrumentPart::bass, {0.01, 0.2, 0.5, 1.0, 1.25, 0.0, 0.35, 0.0, 0.15}},
    {"bass-session", "Session Pocket", "tight studio session bass, melodic and even",
     InstrumentPart::bass, {0.005, 0.05, 0.55, 1.0, 0.95, 0.0, 0.05, 0.0, 0.05}},

    // ---- Guitar ----
    {"guitar-finger", "Fingerstyle", "fingerpicked folk guitar", InstrumentPart::guitar,
     {0.01, 0.0, 0.5, 1.0, 1.1, 0.05, 0.15, 0.0, 0.0}},
    {"guitar-strum", "Strummer", "Nashville strumming", InstrumentPart::guitar,
     {0.0, 0.15, 0.55, 1.2, 0.9, 0.0, 0.0, 0.06, 0.0}},
    {"guitar-funk", "Funky Chops", "funk rhythm guitar", InstrumentPart::guitar,
     {0.0, 0.2, 0.45, 1.4, 0.7, 0.1, 0.05, 0.0, 0.0}},
    {"guitar-harp", "Arpeggio Harp", "harp-like rolling arpeggios", InstrumentPart::guitar,
     {0.0, 0.0, 0.5, 0.9, 1.15, 0.0, 0.1, 0.03, 0.0}},
    {"guitar-virtuoso", "Virtuoso Legato", "legato rock lead with wide intervallic runs",
     InstrumentPart::guitar, {0.0, 0.1, 0.5, 1.2, 1.2, 0.0, 0.3, 0.0, 0.0}},
    {"guitar-blues-bend", "Blues Bend", "bluesy bends in a laid-back pocket",
     InstrumentPart::guitar, {0.02, 0.2, 0.45, 1.1, 1.1, 0.0, 0.35, 0.0, 0.0}},
    {"guitar-sweet-spot", "Sweet Spot", "sparse vibrato-laden single-note phrasing",
     InstrumentPart::guitar, {0.02, 0.1, 0.4, 1.0, 1.2, 0.0, 0.4, 0.0, 0.0}},
    {"guitar-soul-rhythm", "Soul Rhythm", "gentle syncopated soul rhythm guitar",
     InstrumentPart::guitar, {0.01, 0.15, 0.5, 1.1, 0.95, 0.08, 0.1, 0.0, 0.0}},
    {"guitar-folk-finger", "Folk Finger", "gentle fingerpicked folk accompaniment",
     InstrumentPart::guitar, {0.01, 0.05, 0.45, 0.8, 1.15, 0.04, 0.12, 0.02, 0.0}},

    // ---- Strings ----
    {"strings-legato", "Legato Strings", "section strings", InstrumentPart::strings,
     {0.0, 0.0, 0.4, 0.8, 1.2, 0.0, 0.0, 0.0, 0.0}},
    {"strings-swell", "Slow Swell", "cinematic string swell", InstrumentPart::strings,
     {0.03, 0.0, 0.3, 0.6, 1.35, 0.0, 0.0, 0.0, 0.0}},
    {"strings-pizz", "Pizzicato Bounce", "pizzicato strings", InstrumentPart::strings,
     {0.0, 0.0, 0.5, 1.3, 0.55, 0.0, 0.0, 0.0, 0.0}},
    {"strings-tremolo", "Tremolo Shimmer", "tremolo strings", InstrumentPart::strings,
     {0.02, 0.0, 0.4, 0.7, 1.4, 0.0, 0.0, 0.0, 0.0}},

    // ---- Lead ----
    {"lead-vocal", "Vocal Line", "phrased R&B vocal lead", InstrumentPart::lead,
     {0.0, 0.2, 0.45, 1.1, 1.15, 0.0, 0.3, 0.0, 0.0}},
    {"lead-flute", "Flute Run", "jazz flute", InstrumentPart::lead,
     {0.0, 0.1, 0.5, 0.9, 0.85, 0.0, 0.15, 0.0, 0.0}},
    {"lead-belter", "Vibrato Belter", "big soul vocal", InstrumentPart::lead,
     {0.0, 0.15, 0.5, 1.3, 1.05, 0.0, 0.2, 0.0, 0.0}},
    {"lead-pentatonic", "Pentatonic Searcher", "blues pentatonic phrasing",
     InstrumentPart::lead, {0.02, 0.2, 0.5, 1.0, 1.1, 0.0, 0.25, 0.0, 0.0}},
    {"lead-vibes", "Vibes", "syncopated vibraphone lines", InstrumentPart::lead,
     {0.01, 0.2, 0.5, 0.9, 1.1, 0.0, 0.15, 0.0, 0.0}},
    {"lead-horn", "Session Horn", "tight studio horn section", InstrumentPart::lead,
     {0.0, 0.05, 0.55, 1.0, 0.9, 0.0, 0.05, 0.0, 0.0}},

    // ---- Pad ----
    {"pad-warm", "Warm Pad", "analog warm pad", InstrumentPart::pad,
     {0.0, 0.0, 0.45, 0.7, 1.25, 0.0, 0.0, 0.0, 0.0}},
    {"pad-air", "Air Pad", "airy cinematic pad", InstrumentPart::pad,
     {0.04, 0.0, 0.35, 0.6, 1.15, 0.0, 0.0, 0.0, 0.0}},
    {"pad-drone", "Dark Drone", "dark sustained drone", InstrumentPart::pad,
     {0.0, 0.0, 0.4, 0.6, 1.45, 0.0, 0.0, 0.0, 0.0}},
    {"pad-shimmer", "Shimmer Bed", "shimmering ambient bed", InstrumentPart::pad,
     {0.03, 0.0, 0.4, 0.7, 1.2, 0.0, 0.0, 0.0, 0.0}},

    // ---- Drums ----
    {"drums-pocket", "Pocket Groove", "solid studio backbeat", InstrumentPart::drums,
     {0.005, 0.05, 0.5, 1.1, 0.9, 0.1, 0.0, 0.0, 0.0}},
    {"drums-shuffle", "Shuffle", "swung shuffle with ghost notes", InstrumentPart::drums,
     {0.01, 0.4, 0.45, 1.2, 0.95, 0.25, 0.0, 0.0, 0.0}},
    {"drums-half-time", "Half-Time Shuffle", "half-time shuffle with a rolling triplet feel",
     InstrumentPart::drums, {0.015, 0.45, 0.45, 1.3, 1.0, 0.3, 0.0, 0.0, 0.0}},
    {"drums-ghost-fill", "Ghost Fill", "ghosted snare fills", InstrumentPart::drums,
     {0.0, 0.1, 0.5, 1.4, 0.8, 0.35, 0.0, 0.0, 0.0}},

    // ---- Vocals ----
    {"vocals-close", "Close Harmony", "a cappella block harmony", InstrumentPart::vocals,
     {0.0, 0.05, 0.5, 1.1, 1.2, 0.0, 0.15, 0.02, 0.0}},
    {"vocals-gospel", "Gospel Stack", "church choir stack", InstrumentPart::vocals,
     {0.01, 0.2, 0.45, 1.4, 1.05, 0.1, 0.25, 0.01, 0.0}},
    {"vocals-airy", "Airy Pad", "breathy floating harmonies", InstrumentPart::vocals,
     {0.03, 0.0, 0.35, 0.7, 1.35, 0.0, 0.05, 0.0, 0.0}},
    {"vocals-doo-wop", "Doo-Wop", "tight staccato backing answers", InstrumentPart::vocals,
     {0.0, 0.1, 0.5, 1.2, 0.8, 0.05, 0.1, 0.04, 0.0}},
    {"vocals-barbershop", "Barbershop Ring", "four-part barbershop close harmony",
     InstrumentPart::vocals, {0.01, 0.0, 0.4, 0.9, 1.3, 0.0, 0.1, 0.0, 0.0}},
    {"vocals-answer", "Call & Response", "gospel call-and-response answers",
     InstrumentPart::vocals, {0.005, 0.1, 0.5, 1.2, 0.7, 0.0, 0.1, 0.0, 0.0}},
    {"vocals-chop", "Vocal Chop", "chopped vocal-sample stutters",
     InstrumentPart::vocals, {0.0, 0.0, 0.6, 1.0, 0.45, 0.15, 0.0, 0.0, 0.0}},
    {"vocals-gang", "Gang Vocals", "crowd shout-along hooks", InstrumentPart::vocals,
     {0.0, 0.0, 0.65, 1.5, 0.5, 0.05, 0.0, 0.0, 0.0}},
    {"vocals-stack", "Jazz Stack", "Take-6-style vocal jazz stack", InstrumentPart::vocals,
     {0.0, 0.1, 0.45, 1.1, 1.15, 0.0, 0.2, 0.03, 0.0}},
    {"vocals-whisper", "Whisper Bed", "intimate whispered layer", InstrumentPart::vocals,
     {0.04, 0.0, 0.3, 0.6, 1.0, 0.0, 0.0, 0.0, 0.0}},
}};

} // namespace

auto instrumentPartName(InstrumentPart part) noexcept -> std::string_view {
    return partNames[static_cast<std::size_t>(part)];
}

auto playerStyle(int index) noexcept -> const PlayerStyle & {
    const auto wrapped = ((index % playerStyleCount) + playerStyleCount) % playerStyleCount;
    return styles[static_cast<std::size_t>(wrapped)];
}

auto findPlayerStyle(std::string_view id) noexcept -> std::optional<int> {
    for (int index = 0; index < playerStyleCount; ++index) {
        if (styles[static_cast<std::size_t>(index)].id == id) {
            return index;
        }
    }
    return std::nullopt;
}

auto firstStyleForPart(InstrumentPart part) noexcept -> int {
    for (int index = 0; index < playerStyleCount; ++index) {
        if (styles[static_cast<std::size_t>(index)].part == part) {
            return index;
        }
    }
    return 0;
}

auto styleCountForPart(InstrumentPart part) noexcept -> int {
    int count = 0;
    for (const auto &style : styles) {
        if (style.part == part) {
            ++count;
        }
    }
    return count;
}

void applyPerformance(std::vector<midi::Note> &notes, InstrumentPart part,
                      const PerformanceTraits &traits, double sectionStart,
                      common::Rng &rng) {
    if (notes.empty()) {
        return;
    }

    std::vector<midi::Note> out;
    out.reserve(notes.size() + notes.size() / 2);
    double lastStrumStart = -1.0;
    int strumIndex = 0;

    for (auto note : notes) {
        // Swing: slide the off-beat 16th of each 8th pair toward the triplet.
        const double sixteenth = std::fmod(std::max(0.0, note.startBeats), 0.5);
        const bool offBeat = sixteenth > 1.0e-6 && sixteenth < 0.5 - 1.0e-6;
        const double start = note.startBeats + traits.timingOffsetBeats +
                             (offBeat ? traits.swingAmount / 12.0 : 0.0);

        // Velocity: curve the dynamics, accent the beat, leave the rest softer.
        const double beatPos = std::fmod(std::max(0.0, start), 4.0);
        const bool onBeat = std::abs(beatPos - std::round(beatPos)) < 1.0e-6;
        auto shaped = static_cast<double>(note.velocity) / 127.0;
        shaped = traits.velocityFloor +
                 (1.0 - traits.velocityFloor) * std::pow(shaped, traits.velocityCurve);
        if (!onBeat) {
            shaped *= 0.86;
        }
        note.velocity = std::clamp(static_cast<int>(std::lround(shaped * 127.0)), 1, 127);
        note.lengthBeats = std::max(1.0 / 480.0, note.lengthBeats * traits.legato);
        note.startBeats = std::max(sectionStart, start);

        // Strum: roll notes that begin together.
        if (traits.strumSpreadBeats > 0.0) {
            if (std::abs(note.startBeats - lastStrumStart) > 1.0e-6) {
                lastStrumStart = note.startBeats;
                strumIndex = 0;
            } else {
                ++strumIndex;
            }
            note.startBeats += traits.strumSpreadBeats * static_cast<double>(strumIndex);
        }
        out.push_back(note);

        // Ghost 16th after the hit (comp parts only).
        if (traits.ghostChance > 0.0 && part != InstrumentPart::bass &&
            rng.unit() < traits.ghostChance) {
            auto ghost = note;
            ghost.startBeats = note.startBeats + 0.25;
            ghost.lengthBeats = 1.0 / 8.0;
            ghost.velocity = std::max(1, note.velocity / 3);
            out.push_back(ghost);
        }

        // Grace note a semitone below, right before the hit.
        if (traits.ornamentChance > 0.0 &&
            (part == InstrumentPart::lead || part == InstrumentPart::keys ||
             part == InstrumentPart::guitar) &&
            rng.unit() < traits.ornamentChance && note.pitch > 0) {
            auto grace = note;
            grace.pitch = note.pitch - 1;
            grace.startBeats = std::max(sectionStart, note.startBeats - 0.05);
            grace.lengthBeats = 1.0 / 32.0;
            grace.velocity = std::max(1, note.velocity - 12);
            out.push_back(grace);
        }

        // Bass octave answer after the note.
        if (traits.octaveDropChance > 0.0 && part == InstrumentPart::bass &&
            note.pitch >= 12 && rng.unit() < traits.octaveDropChance) {
            auto drop = note;
            drop.pitch = note.pitch - 12;
            drop.startBeats = note.startBeats + note.lengthBeats;
            drop.lengthBeats = 0.25;
            drop.velocity = std::max(1, note.velocity - 20);
            out.push_back(drop);
        }
    }

    std::sort(out.begin(), out.end(), [](const midi::Note &a, const midi::Note &b) {
        if (a.startBeats != b.startBeats) {
            return a.startBeats < b.startBeats;
        }
        return a.pitch < b.pitch;
    });
    notes = std::move(out);
}

} // namespace smokin::music
