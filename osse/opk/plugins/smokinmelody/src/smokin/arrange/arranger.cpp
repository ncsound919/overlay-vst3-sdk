#include "smokin/arrange/arranger.hpp"

#include "smokin/common/rng.hpp"
#include "smokin/music/chord.hpp"
#include "smokin/music/theory.hpp"
#include "smokin/music/voicing.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace smokin::arrange {
namespace {

using harmony::AccentStyle;
using harmony::BassStyle;
using harmony::Groove;
using harmony::Strain;

constexpr int stepsPerBar = 16;

// Bass tones are chord-relative, not fixed semitones.
enum class BassTone : int { root = 0, third, fifth, seventh, octave, approach };

struct BassHit {
    int step;
    BassTone tone;
    int lengthSteps;
    int velocity;
};

struct AccentHit {
    int step;
    int lengthSteps;
    int velocity;
};

struct DrumHit {
    int step;
    int note;
    int velocity;
};

auto stepToBeats(int step, const Groove &groove) -> double {
    double beats = static_cast<double>(step) * 0.25;
    if (step % 2 == 1) {
        beats += groove.swing * 0.0833;
    }
    return beats;
}

auto toneSemitone(const music::Chord &chord, BassTone tone) -> int {
    const auto intervals = music::chord_intervals(chord.quality());
    const auto at = [&intervals](std::size_t index, int fallback) {
        return index < intervals.size() ? intervals[index] : fallback;
    };
    switch (tone) {
    case BassTone::root: return 0;
    case BassTone::third: return at(1, 4);
    case BassTone::fifth: return at(2, 7);
    case BassTone::seventh: return at(3, 10);
    case BassTone::octave: return 12;
    case BassTone::approach: return 11; // chromatic approach from below
    }
    return 0;
}

auto bassPitch(const music::Chord &chord, BassTone tone) -> int {
    int pitch = 36 + static_cast<int>(chord.root()) + toneSemitone(chord, tone);
    while (pitch > 47) {
        pitch -= 12;
    }
    while (pitch < 28) {
        pitch += 12;
    }
    return pitch;
}

auto bassPattern(BassStyle style) -> std::vector<BassHit> {
    switch (style) {
    case BassStyle::eight08:
        return {{0, BassTone::root, 8, 112}, {8, BassTone::root, 4, 96},
                {12, BassTone::octave, 4, 90}};
    case BassStyle::walk:
        return {{0, BassTone::root, 3, 100}, {4, BassTone::third, 3, 96},
                {8, BassTone::fifth, 3, 98}, {12, BassTone::seventh, 3, 92}};
    case BassStyle::pump:
        return {{0, BassTone::root, 3, 108}, {4, BassTone::octave, 3, 94},
                {8, BassTone::root, 3, 108}, {12, BassTone::octave, 3, 94}};
    case BassStyle::subSlide:
        return {{0, BassTone::root, 8, 112}, {10, BassTone::root, 2, 88},
                {12, BassTone::fifth, 4, 92}};
    case BassStyle::slap:
        return {{0, BassTone::root, 2, 104}, {3, BassTone::octave, 2, 88},
                {6, BassTone::fifth, 2, 96}, {10, BassTone::root, 2, 100},
                {14, BassTone::third, 2, 84}};
    case BassStyle::pedal:
        return {{0, BassTone::root, 16, 100}};
    case BassStyle::soulPocket:
        return {{0, BassTone::root, 3, 100}, {3, BassTone::octave, 2, 84},
                {6, BassTone::fifth, 2, 92}, {8, BassTone::root, 3, 96},
                {11, BassTone::seventh, 2, 80}, {14, BassTone::approach, 2, 88}};
    case BassStyle::eighties:
        return {{0, BassTone::root, 2, 104}, {2, BassTone::octave, 2, 88},
                {4, BassTone::root, 2, 100}, {6, BassTone::octave, 2, 88},
                {8, BassTone::fifth, 2, 98}, {10, BassTone::octave, 2, 86},
                {12, BassTone::root, 2, 100}, {14, BassTone::octave, 2, 88}};
    }
    return {{0, BassTone::root, 16, 100}};
}

struct CompHit {
    int step;
    int lengthSteps;
    int velocity;
};

struct RhythmHit {
    int step;
    int lengthSteps;
    int tone; // chord-tone index
    int velocity;
};

struct VocalHit {
    int step;
    int lengthSteps;
    int velocity;
};

/// Backing-vocal figure per strain: where the close lands, not which notes.
/// The close itself is always chord tones (Take-6-style block harmony).
auto vocalPattern(Strain strain) -> std::vector<VocalHit> {
    switch (strain) {
    case Strain::trap:
        return {{0, 4, 84}, {10, 2, 76}};
    case Strain::drill:
        return {{0, 3, 84}, {7, 2, 76}, {12, 2, 72}};
    case Strain::house:
        return {{0, 2, 90}, {4, 1, 78}, {8, 2, 86}, {12, 1, 78}};
    case Strain::pop:
        return {{0, 4, 88}, {8, 4, 82}};
    case Strain::jazz:
        return {{2, 2, 84}, {8, 2, 78}, {14, 1, 74}};
    case Strain::gospel:
        return {{0, 2, 96}, {3, 1, 84}, {8, 2, 94}, {11, 1, 82}, {14, 2, 90}};
    case Strain::hipHop:
        return {{0, 4, 82}, {8, 2, 76}};
    case Strain::rnb:
        return {{0, 4, 86}, {8, 3, 80}};
    case Strain::neoSoul:
        return {{0, 3, 88}, {6, 2, 78}, {10, 3, 84}};
    }
    return {{0, 4, 84}};
}

// ---- Background-vocal writing styles ---------------------------------------
// One flavor per player style in the vocals block. The flavor decides how the
// close is written (block, arpeggio, chop, whisper...), the player traits
// decide how it is performed. Vocabulary follows the standard BGV roles:
// tight block harmonies, ooh/aah pads, call-and-response answers, unison and
// octave doubles, gang vocals, ad-libs, vocal chops, doo-wop, barbershop,
// gospel stacks and jazz vocal stacks.

constexpr int vocalChannel = 5;

enum class VocalFlavor {
    block,
    gospel,
    pad,
    dooWop,
    barbershop,
    answer,
    chop,
    gang,
    stack,
    whisper,
};

VocalFlavor vocalFlavorFor(std::string_view id) {
    if (id == "vocals-gospel") return VocalFlavor::gospel;
    if (id == "vocals-airy") return VocalFlavor::pad;
    if (id == "vocals-doo-wop") return VocalFlavor::dooWop;
    if (id == "vocals-barbershop") return VocalFlavor::barbershop;
    if (id == "vocals-answer") return VocalFlavor::answer;
    if (id == "vocals-chop") return VocalFlavor::chop;
    if (id == "vocals-gang") return VocalFlavor::gang;
    if (id == "vocals-stack") return VocalFlavor::stack;
    if (id == "vocals-whisper") return VocalFlavor::whisper;
    return VocalFlavor::block;
}

void addVocalNote(midi::Track &track, int pitch, double start, double length, int velocity) {
    track.notes.push_back({vocalChannel, pitch, start, std::max(0.125, length),
                           std::clamp(velocity, 1, 127)});
}

/// The chip-formant onset: a short scoop a semitone under the close reads as
/// the syllable attack of a sung vowel (skipped across the bar line).
void addVocalScoop(midi::Track &track, int pitch, double start, double barStart,
                   int velocity) {
    if (start - 0.125 < barStart) return;
    addVocalNote(track, pitch - 1, start - 0.125, 0.125, velocity - 24);
}

bool voicingHas(const music::Voicing &voiced, int pitch) {
    for (const auto &note : voiced.notes()) {
        if (note.midi() == pitch) return true;
    }
    return false;
}

void renderVocals(midi::Track &track, const music::Chord &chord,
                  const music::Voicing &voiced, const std::vector<VocalHit> &hits,
                  VocalFlavor flavor, const Groove &groove, double barStart,
                  double sectionEnd) {
    const auto notes = voiced.notes();
    if (notes.empty() || hits.empty()) return;
    const bool lastBar = barStart + 4.0 >= sectionEnd - 1e-9;
    const double barEnd = std::min(barStart + 4.0, sectionEnd);
    const int top = notes.back().midi();
    const std::size_t firstClose = notes.size() > 3 ? notes.size() - 3 : 0;
    // The bass singer / barbershop bass sits under the close, on the root.
    const int bass = 48 + static_cast<int>(chord.root());
    const auto startOf = [&](const VocalHit &hit) {
        return barStart + stepToBeats(hit.step, groove) + groove.laidBack;
    };

    if (flavor == VocalFlavor::pad) {
        // Oohs and aahs: one sustained close per bar, no syllables.
        const double length = barEnd - barStart - (lastBar ? 0.0 : 0.25);
        for (const auto &note : notes) addVocalNote(track, note.midi(), barStart, length, 52);
        return;
    }

    for (std::size_t h = 0; h < hits.size(); ++h) {
        const VocalHit &hit = hits[h];
        const double start = startOf(hit);
        if (start >= sectionEnd - 0.125) continue;
        // The answer sings the second half of the bar; the bar's last hit
        // always answers so a sparse strain never leaves the bar silent.
        if (flavor == VocalFlavor::answer && hit.step < 8 && h + 1 != hits.size()) {
            continue;
        }
        const bool finalHit = lastBar && h + 1 == hits.size();
        const double length =
            finalHit ? std::max(0.25, sectionEnd - start)
                     : std::min(static_cast<double>(hit.lengthSteps) * 0.25,
                                sectionEnd - start);

        switch (flavor) {
        case VocalFlavor::block:
            addVocalScoop(track, top, start, barStart, hit.velocity);
            for (std::size_t i = firstClose; i < notes.size(); ++i) {
                const int rank = static_cast<int>(notes.size() - 1 - i);
                addVocalNote(track, notes[i].midi(),
                             start + 0.015 * static_cast<double>(i - firstClose), length,
                             hit.velocity - rank * 4);
            }
            break;
        case VocalFlavor::gospel:
            addVocalScoop(track, top, start, barStart, hit.velocity);
            for (std::size_t i = 0; i < notes.size(); ++i) {
                addVocalNote(track, notes[i].midi(), start + 0.01 * static_cast<double>(i),
                             length,
                             hit.velocity - static_cast<int>(notes.size() - 1 - i) * 3);
            }
            // A chord-tone turn closes the bar (the next-highest close tone).
            if (h + 1 == hits.size() && notes.size() >= 2) {
                addVocalNote(track, notes[notes.size() - 2].midi(), start + length * 0.5,
                             0.125, hit.velocity - 30);
            }
            break;
        case VocalFlavor::dooWop: {
            // Nonsense syllables spell the chord one note at a time over an
            // anchored bass singer.
            if (!voicingHas(voiced, bass)) {
                addVocalNote(track, bass, start, std::max(0.25, length),
                             hit.velocity - 6);
            }
            int steps = hit.lengthSteps;
            std::size_t i = 0;
            double at = start;
            while (steps-- > 0 && at < sectionEnd) {
                addVocalNote(track, notes[i % notes.size()].midi(), at, 0.25,
                             hit.velocity - static_cast<int>(i % 2) * 6);
                at += 0.25;
                ++i;
            }
            break;
        }
        case VocalFlavor::barbershop:
            addVocalScoop(track, top, start, barStart, hit.velocity);
            if (!voicingHas(voiced, bass)) {
                addVocalNote(track, bass, start, std::max(0.25, length),
                             hit.velocity - 8);
            }
            for (const auto &note : notes) {
                addVocalNote(track, note.midi(), start, length, hit.velocity - 4);
            }
            break;
        case VocalFlavor::answer:
            addVocalScoop(track, top, start, barStart, hit.velocity);
            for (std::size_t i = firstClose; i < notes.size(); ++i) {
                addVocalNote(track, notes[i].midi(), start, std::min(0.5, length),
                             hit.velocity);
            }
            break;
        case VocalFlavor::chop: {
            // Sliced fragments: stutter the top and a close tone as 16ths.
            const int low = notes[firstClose].midi();
            for (int i = 0; i < 4; ++i) {
                const double at = start + static_cast<double>(i) * 0.125;
                if (at >= sectionEnd) break;
                addVocalNote(track, i % 2 == 0 ? top : low, at, 0.1,
                             hit.velocity - 8 + (i % 2) * 4);
            }
            break;
        }
        case VocalFlavor::gang:
            for (const auto &note : notes) {
                addVocalNote(track, note.midi(), start, 0.2, hit.velocity + 6);
            }
            break;
        case VocalFlavor::stack:
            addVocalScoop(track, top, start, barStart, hit.velocity);
            if (!voicingHas(voiced, bass)) {
                addVocalNote(track, bass, start, std::max(0.25, length),
                             hit.velocity - 10);
            }
            for (const auto &note : notes) {
                addVocalNote(track, note.midi(), start + 0.02, length, hit.velocity - 4);
            }
            addVocalNote(track, top + 12, start + 0.04, length * 0.75,
                         hit.velocity - 18);
            break;
        case VocalFlavor::whisper:
            addVocalNote(track, top, start, 0.2, hit.velocity - 20);
            addVocalNote(track, top + 12, start + 0.01, 0.15, hit.velocity - 28);
            break;
        case VocalFlavor::pad:
            break; // handled above
        }
    }
}

/// Melodic rhythm (guitar/keys comping) figure per strain. This is a pitched
/// layer, not drums.
auto rhythmPattern(Strain strain) -> std::vector<RhythmHit> {
    switch (strain) {
    case Strain::trap:
        return {{0, 2, 0, 82}, {6, 2, 1, 76}, {10, 2, 0, 80}, {14, 2, 2, 72}};
    case Strain::drill:
        return {{0, 1, 0, 84}, {2, 1, 1, 74}, {3, 1, 2, 78}, {8, 1, 0, 82},
                {10, 1, 1, 74}, {11, 1, 2, 78}, {14, 1, 0, 80}};
    case Strain::house:
        return {{2, 1, 0, 86}, {6, 1, 1, 82}, {10, 1, 2, 86}, {14, 1, 0, 82}};
    case Strain::pop:
        return {{0, 2, 0, 88}, {4, 2, 1, 82}, {8, 2, 2, 86}, {12, 2, 0, 82}};
    case Strain::jazz:
        return {{0, 2, 0, 84}, {6, 2, 1, 76}, {8, 2, 2, 82}, {14, 1, 0, 72}};
    case Strain::gospel:
        return {{0, 1, 0, 90}, {3, 1, 1, 80}, {6, 1, 2, 86}, {8, 1, 0, 88},
                {11, 1, 1, 80}, {14, 1, 2, 84}};
    case Strain::hipHop:
        return {{0, 2, 0, 86}, {4, 1, 1, 76}, {7, 1, 2, 72}, {10, 2, 0, 84},
                {13, 1, 1, 74}};
    case Strain::rnb:
        return {{0, 3, 0, 82}, {8, 2, 1, 76}, {11, 1, 2, 72}, {14, 1, 0, 74}};
    case Strain::neoSoul:
        return {{0, 2, 0, 78}, {3, 1, 1, 70}, {6, 2, 2, 76}, {9, 1, 0, 68},
                {12, 2, 1, 74}, {15, 1, 2, 66}};
    }
    return {};
}

/// Keys/rhodes comping figure per strain.
auto compingPattern(Strain strain) -> std::vector<CompHit> {    switch (strain) {
    case Strain::trap:
        return {{0, 6, 92}, {6, 2, 80}, {10, 4, 86}, {14, 2, 72}};
    case Strain::drill:
        return {{0, 8, 92}, {6, 2, 78}, {10, 6, 86}};
    case Strain::house:
        return {{0, 2, 100}, {2, 2, 84}, {6, 2, 88}, {10, 2, 88}, {14, 2, 92}};
    case Strain::pop:
        return {{0, 8, 92}, {8, 8, 88}};
    case Strain::jazz:
        return {{0, 3, 88}, {6, 2, 76}, {8, 3, 84}, {14, 2, 74}};
    case Strain::gospel:
        return {{0, 4, 96}, {3, 2, 84}, {6, 4, 92}, {11, 2, 82}, {14, 2, 88}};
    case Strain::hipHop:
        return {{0, 6, 92}, {6, 2, 80}, {10, 6, 86}};
    case Strain::rnb:
        return {{0, 8, 88}, {8, 4, 84}, {12, 4, 78}};
    case Strain::neoSoul:
        return {{0, 6, 84}, {7, 3, 72}, {10, 4, 80}, {14, 2, 68}};
    }
    return {{0, 16, 90}};
}

auto accentPattern(Strain strain, AccentStyle style) -> std::vector<AccentHit> {
    if (style == AccentStyle::none) {
        return {};
    }
    const bool stab = style == AccentStyle::stabs;
    const bool pluck = style == AccentStyle::plucks;
    const bool horn = style == AccentStyle::horns;

    switch (strain) {
    case Strain::trap:
        if (stab) return {{3, 1, 96}, {10, 1, 90}, {14, 2, 100}};
        if (pluck) return {{2, 1, 90}, {9, 1, 86}};
        break;
    case Strain::drill:
        if (pluck) return {{2, 1, 92}, {5, 1, 86}, {9, 1, 90}, {13, 1, 84}};
        if (stab) return {{6, 2, 98}, {14, 2, 92}};
        break;
    case Strain::house:
        if (pluck) return {{2, 1, 84}, {6, 1, 88}, {10, 1, 84}, {14, 1, 88}};
        if (stab) return {{6, 2, 96}, {14, 2, 92}};
        break;
    case Strain::pop:
        if (pluck) return {{2, 1, 86}, {10, 1, 86}};
        if (stab) return {{6, 2, 94}, {14, 2, 94}};
        break;
    case Strain::jazz:
        if (horn) return {{8, 4, 94}};
        if (stab) return {{3, 1, 84}, {11, 1, 84}};
        break;
    case Strain::gospel:
        if (stab) return {{3, 2, 100}, {11, 2, 96}};
        if (horn) return {{8, 4, 96}};
        break;
    case Strain::hipHop:
        if (stab) return {{6, 2, 96}, {14, 2, 92}};
        if (pluck) return {{3, 1, 88}, {11, 1, 88}};
        break;
    case Strain::rnb:
        if (pluck) return {{3, 1, 82}, {7, 1, 78}, {11, 1, 82}, {15, 1, 78}};
        if (stab) return {{6, 2, 90}, {14, 2, 90}};
        break;
    case Strain::neoSoul:
        if (horn) return {{2, 2, 90}, {10, 2, 86}};
        if (pluck) return {{3, 1, 80}, {7, 1, 76}, {11, 1, 80}, {15, 1, 76}};
        break;
    }
    return {{6, 1, 90}};
}

auto drumPattern(Strain strain) -> std::vector<DrumHit> {
    std::vector<DrumHit> hits;
    const auto hat8 = [&hits](int velocity) {
        for (int step = 0; step < stepsPerBar; step += 2) {
            hits.push_back({step, 42, velocity});
        }
    };
    switch (strain) {
    case Strain::trap:
        for (const int step : {0, 6, 10}) hits.push_back({step, 36, 112});
        hits.push_back({8, 38, 100});
        hat8(78);
        for (const int step : {13, 15}) hits.push_back({step, 42, 66});
        hits.push_back({14, 46, 72});
        break;
    case Strain::drill:
        for (const int step : {0, 3, 7, 10}) hits.push_back({step, 36, 110});
        hits.push_back({8, 38, 102});
        hat8(76);
        for (const int step : {13, 14}) hits.push_back({step, 42, 62});
        break;
    case Strain::house:
        for (const int step : {0, 4, 8, 12}) hits.push_back({step, 36, 112});
        for (const int step : {4, 12}) hits.push_back({step, 39, 98});
        for (int step = 1; step < stepsPerBar; step += 2) hits.push_back({step, 42, 70});
        for (const int step : {2, 6, 10, 14}) hits.push_back({step, 46, 84});
        break;
    case Strain::pop:
        for (const int step : {0, 8}) hits.push_back({step, 36, 104});
        for (const int step : {4, 12}) hits.push_back({step, 38, 98});
        hat8(72);
        break;
    case Strain::jazz:
        for (int step = 0; step < stepsPerBar; step += 2) hits.push_back({step, 51, 82});
        for (const int step : {0, 10}) hits.push_back({step, 36, 80});
        hits.push_back({8, 38, 58});
        break;
    case Strain::gospel:
        for (const int step : {0, 7, 10}) hits.push_back({step, 36, 108});
        for (const int step : {4, 12}) hits.push_back({step, 38, 100});
        hat8(76);
        hits.push_back({14, 46, 80});
        break;
    case Strain::hipHop:
        for (const int step : {0, 10}) hits.push_back({step, 36, 110});
        for (const int step : {4, 12}) hits.push_back({step, 38, 104});
        hat8(74);
        break;
    case Strain::rnb:
        for (const int step : {0, 7}) hits.push_back({step, 36, 98});
        for (const int step : {4, 12}) hits.push_back({step, 38, 90});
        hat8(66);
        break;
    case Strain::neoSoul:
        for (const int step : {0, 7, 11}) hits.push_back({step, 36, 94});
        for (const int step : {4, 12}) hits.push_back({step, 38, 86});
        for (int step = 0; step < stepsPerBar; step += 2) hits.push_back({step, 42, 62});
        hits.push_back({9, 38, 40});
        break;
    }
    return hits;
}

/// The SMF is replayed verbatim by a DAW, so make the rendered notes honest:
/// clamp every note to the section (a note crossing the loop end loses its
/// note-off when the host loops) and cut a note where its own pitch retriggers
/// (the first note-off would kill the second note). Monophonic parts are also
/// cut at the next onset of any pitch.
void trimNotes(std::vector<midi::Note> &notes, double sectionBeats, bool monophonic) {
    constexpr double minLength = 1.0 / 480.0; // one tick at the writer's PPQ
    constexpr double epsilon = 1e-9;

    // A note that starts outside the section has no room for a note-off.
    notes.erase(std::remove_if(notes.begin(), notes.end(),
                               [sectionBeats](const midi::Note &note) {
                                   return note.startBeats >= sectionBeats - epsilon;
                               }),
                notes.end());

    for (auto &note : notes) {
        note.startBeats = std::max(0.0, note.startBeats);
        const auto room = std::max(minLength, sectionBeats - note.startBeats);
        note.lengthBeats = std::clamp(note.lengthBeats, minLength, room);
    }

    std::sort(notes.begin(), notes.end(), [](const midi::Note &a, const midi::Note &b) {
        if (a.startBeats != b.startBeats) {
            return a.startBeats < b.startBeats;
        }
        return a.pitch < b.pitch;
    });

    // Cut at retriggers: monophonic parts at any next onset, polyphonic parts
    // only where the same pitch starts again. A retrigger on the same tick
    // replaces the earlier note instead of leaving a zero-length overlap.
    std::vector<midi::Note> kept;
    kept.reserve(notes.size());
    for (const auto &note : notes) {
        if (monophonic) {
            while (!kept.empty()) {
                auto &previous = kept.back();
                const auto gap = note.startBeats - previous.startBeats;
                if (gap >= previous.lengthBeats) {
                    break;
                }
                if (gap <= minLength) {
                    kept.pop_back();
                    continue;
                }
                previous.lengthBeats = gap;
                break;
            }
        } else {
            for (std::size_t j = kept.size(); j-- > 0;) {
                auto &earlier = kept[j];
                if (earlier.pitch != note.pitch) {
                    continue;
                }
                const auto gap = note.startBeats - earlier.startBeats;
                if (gap < earlier.lengthBeats) {
                    if (gap <= minLength) {
                        kept.erase(kept.begin() + static_cast<std::ptrdiff_t>(j));
                    } else {
                        earlier.lengthBeats = gap;
                    }
                }
                break;
            }
        }
        kept.push_back(note);
    }
    notes = std::move(kept);
}

} // namespace

auto arrangeSection(const music::Progression &progression, const Groove &groove,
                    BassStyle bassStyle, AccentStyle accentStyle, Strain strain,
                    const ArrangeOptions &options) -> midi::Song {
    const int bars = options.bars > 0 ? options.bars : progression.bars();
    const bool fill = options.drums && bars > 1;

    std::vector<music::Chord> chords;
    chords.reserve(static_cast<std::size_t>(bars));
    for (const auto &event : progression.events()) {
        for (int i = 0; i < event.bars; ++i) {
            chords.push_back(event.chord);
        }
    }
    while (static_cast<int>(chords.size()) < bars) {
        chords.push_back(chords.empty()
                             ? music::Chord{music::PitchClass::c, music::ChordQuality::major}
                             : chords.back());
    }

    midi::Song song;
    song.bpm = 120;
    midi::Track progressionTrack{"Progression"};
    midi::Track bassTrack{"Bass"};
    midi::Track accentTrack{"Accents"};
    midi::Track rhythmTrack{"Rhythm"};
    midi::Track vocalTrack{"Vocals"};
    midi::Track drumTrack{"Drums"};

    const auto bassHits = bassPattern(bassStyle);
    const auto accents = accentPattern(strain, accentStyle);
    const auto rhythmHits = rhythmPattern(strain);
    const auto vocalHits = vocalPattern(strain);
    const auto drums = drumPattern(options.drumStrain >= 0
                                       ? static_cast<Strain>(options.drumStrain)
                                       : strain);

    const auto sectionBeats = static_cast<double>(bars) * 4.0;

    std::optional<music::Voicing> previous;
    std::optional<music::Voicing> rhythmPrevious;
    std::optional<music::Voicing> vocalPrevious;
    const auto comp = compingPattern(strain);

    // Background-vocal styling: the picker (or the seed) selects both the
    // performance traits and the close flavor.
    const int vocalsBase = music::firstStyleForPart(music::InstrumentPart::vocals);
    const int vocalsCount =
        std::max(1, music::styleCountForPart(music::InstrumentPart::vocals));
    const int vocalsConfigured =
        options.playerStyles[static_cast<std::size_t>(music::InstrumentPart::vocals)];
    common::Rng vocalStyleRng(options.seed ^ 0x5EEDF00DULL);
    const int vocalsStyleIndex =
        vocalsConfigured >= 0
            ? vocalsBase + vocalsConfigured % vocalsCount
            : vocalsBase + static_cast<int>(
                               vocalStyleRng.uniform(static_cast<std::uint32_t>(vocalsCount)));
    const VocalFlavor vocalFlavor = vocalFlavorFor(music::playerStyle(vocalsStyleIndex).id);
    for (int bar = 0; bar < bars; ++bar) {
        common::Rng rng(options.seed + static_cast<std::uint64_t>(bar) * 131U);
        const auto &chord = chords[static_cast<std::size_t>(bar)];
        const double barStart = static_cast<double>(bar) * 4.0;

        // Timing pocket and velocity looseness (broken-feel microtiming).
        const auto feel = [&](double beat, int baseVelocity) -> std::pair<double, int> {
            if (!options.humanize) {
                return {beat, baseVelocity};
            }
            const double timing = (rng.unit() * 2.0 - 1.0) * groove.humanize * 0.02;
            const int velocity = std::clamp(
                baseVelocity + static_cast<int>(rng.uniform(13)) - 6, 1, 127);
            return {beat + timing, velocity};
        };

        const auto voiced = music::voice_chord_styled(chord, options.registerLow,
                                                      options.registerHigh, options.voicing,
                                                      previous ? &*previous : nullptr,
                                                      options.maxSpan);
        if (voiced) {
            previous = voiced;

            for (const auto &hit : comp) {
                const auto [start, velocity] = feel(
                    barStart + stepToBeats(hit.step, groove) + groove.laidBack, hit.velocity);
                for (const auto &note : voiced->notes()) {
                    progressionTrack.notes.push_back(
                        {1, note.midi(), start, static_cast<double>(hit.lengthSteps) * 0.25,
                         velocity});
                }
            }

            // Accents reuse the upper chord tones.
            const auto &notes = voiced->notes();
            const std::size_t firstAccent = notes.size() > 3 ? notes.size() - 3 : 0;
            for (const auto &hit : accents) {
                const auto [start, velocity] = feel(
                    barStart + stepToBeats(hit.step, groove) + groove.laidBack, hit.velocity);
                for (std::size_t i = firstAccent; i < notes.size(); ++i) {
                    accentTrack.notes.push_back(
                        {3, notes[i].midi(), start,
                         static_cast<double>(hit.lengthSteps) * 0.25, velocity});
                }
            }

            // Melodic rhythm layer (guitar/keys comping), mid register.
            if (const auto rhythmVoiced =
                    music::voice_chord(chord, 52, 76,
                                       rhythmPrevious ? &*rhythmPrevious : nullptr, 24)) {
                rhythmPrevious = rhythmVoiced;
                const auto &rhythmNotes = rhythmVoiced->notes();
                for (const auto &hit : rhythmHits) {
                    const auto [start, velocity] =
                        feel(barStart + stepToBeats(hit.step, groove) + groove.laidBack,
                             hit.velocity);
                    const auto &note = rhythmNotes[static_cast<std::size_t>(hit.tone) %
                                                   rhythmNotes.size()];
                    rhythmTrack.notes.push_back(
                        {4, note.midi(), start,
                         static_cast<double>(hit.lengthSteps) * 0.25, velocity});
                }
            }

            // Background vocals: Take-6-style closes on chord tones, written
            // by the selected style's flavor (block, pad, doo-wop, chop...).
            // The register is wide enough for extended chords; the close
            // itself is the top of the voicing.
            if (const auto vocalVoiced =
                    music::voice_chord(chord, 57, 81,
                                       vocalPrevious ? &*vocalPrevious : nullptr, 21)) {
                vocalPrevious = vocalVoiced;
                renderVocals(vocalTrack, chord, *vocalVoiced, vocalHits, vocalFlavor,
                             groove, barStart, sectionBeats);
            }
        }

        for (const auto &hit : bassHits) {
            const auto [start, velocity] =
                feel(barStart + stepToBeats(hit.step, groove), hit.velocity);
            bassTrack.notes.push_back({2, bassPitch(chord, hit.tone), start,
                                       static_cast<double>(hit.lengthSteps) * 0.25,
                                       velocity});
        }

        // Chromatic approach into the next bar's root.
        if (bar + 1 < bars) {
            const auto &nextChord = chords[static_cast<std::size_t>(bar + 1)];
            int approach = bassPitch(nextChord, BassTone::root) - 1;
            if (approach < 28) {
                approach += 12;
            }
            bassTrack.notes.push_back({2, approach, barStart + stepToBeats(15, groove), 0.25, 82});
        }

        if (options.drums) {
            for (const auto &hit : drums) {
                const int jitter = static_cast<int>(rng.uniform(9)) - 4;
                drumTrack.notes.push_back(
                    {10, hit.note, barStart + stepToBeats(hit.step, groove), 0.2,
                     std::clamp(hit.velocity + jitter, 30, 120)});
            }

            // Small turnarounds keep the loop from feeling copy-pasted.
            if (bar % 2 == 1) {
                drumTrack.notes.push_back({10, 42, barStart + stepToBeats(15, groove), 0.2, 60});
            }
            if (fill && bar == bars - 1) {
                for (int i = 0; i < 3; ++i) {
                    drumTrack.notes.push_back(
                        {10, 38, barStart + stepToBeats(13 + i, groove), 0.2,
                         static_cast<int>(70 + i * 14)});
                }
            }
        }
    }

    // Deeper per-instrument play styles, seeded so a project is reproducible.
    common::Rng performanceRng(options.seed ^ 0xA11CE5EEDULL);
    const auto perform = [&](music::InstrumentPart part, std::vector<midi::Note> &notes) {
        const int base = music::firstStyleForPart(part);
        const int count = std::max(1, music::styleCountForPart(part));
        const int configured = options.playerStyles[static_cast<std::size_t>(part)];
        const int index =
            configured >= 0
                ? base + configured % count
                : base + static_cast<int>(performanceRng.uniform(
                             static_cast<std::uint32_t>(count)));
        music::applyPerformance(notes, part, music::playerStyle(index).traits, 0.0,
                                performanceRng);
    };
    perform(music::InstrumentPart::keys, progressionTrack.notes);
    perform(music::InstrumentPart::bass, bassTrack.notes);
    perform(music::InstrumentPart::lead, accentTrack.notes);
    perform(music::InstrumentPart::guitar, rhythmTrack.notes);
    music::applyPerformance(vocalTrack.notes, music::InstrumentPart::vocals,
                            music::playerStyle(vocalsStyleIndex).traits, 0.0,
                            performanceRng);
    if (options.drums) {
        perform(music::InstrumentPart::drums, drumTrack.notes);
    }

    // Octave answers can fall below the bass register; the bass part keeps it.
    bassTrack.notes.erase(
        std::remove_if(bassTrack.notes.begin(), bassTrack.notes.end(),
                       [](const midi::Note &note) {
                           return note.pitch < 28 || note.pitch > 47;
                       }),
        bassTrack.notes.end());

    trimNotes(progressionTrack.notes, sectionBeats, false);
    trimNotes(bassTrack.notes, sectionBeats, true);
    trimNotes(accentTrack.notes, sectionBeats, false);
    trimNotes(rhythmTrack.notes, sectionBeats, true);
    trimNotes(vocalTrack.notes, sectionBeats, false);
    if (options.drums) {
        trimNotes(drumTrack.notes, sectionBeats, false);
    }

    song.tracks = {std::move(progressionTrack), std::move(bassTrack), std::move(accentTrack),
                   std::move(rhythmTrack), std::move(vocalTrack)};
    if (options.drums) {
        song.tracks.push_back(std::move(drumTrack));
    }
    return song;
}

} // namespace smokin::arrange
