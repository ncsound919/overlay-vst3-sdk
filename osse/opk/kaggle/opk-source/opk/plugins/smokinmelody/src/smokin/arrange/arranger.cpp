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
auto compingPattern(Strain strain) -> std::vector<CompHit> {
    switch (strain) {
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
    midi::Track drumTrack{"Drums"};

    const auto bassHits = bassPattern(bassStyle);
    const auto accents = accentPattern(strain, accentStyle);
    const auto rhythmHits = rhythmPattern(strain);
    const auto drums = drumPattern(options.drumStrain >= 0
                                       ? static_cast<Strain>(options.drumStrain)
                                       : strain);

    std::optional<music::Voicing> previous;
    std::optional<music::Voicing> rhythmPrevious;
    const auto comp = compingPattern(strain);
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

    song.tracks = {std::move(progressionTrack), std::move(bassTrack), std::move(accentTrack),
                   std::move(rhythmTrack)};
    if (options.drums) {
        song.tracks.push_back(std::move(drumTrack));
    }
    return song;
}

} // namespace smokin::arrange
