#include "smokin/harmony/song.hpp"

#include "smokin/harmony/generator.hpp"
#include "smokin/music/chord.hpp"
#include "smokin/music/pitch.hpp"
#include "smokin/music/progression.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace smokin::harmony {
namespace {

using music::Chord;
using music::ChordEvent;
using music::ChordQuality;
using music::Key;
using music::Progression;
using music::SectionKind;

/// Arrangement energy per section: drives the generator's colour scales.
constexpr auto energyFor(SectionKind kind) noexcept -> int {
    switch (kind) {
    case SectionKind::intro:
        return 25;
    case SectionKind::verse:
        return 45;
    case SectionKind::preChorus:
        return 60;
    case SectionKind::chorus:
        return 85;
    case SectionKind::postChorus:
        return 80;
    case SectionKind::bridge:
        return 55;
    case SectionKind::breakdown:
        return 35;
    case SectionKind::build:
        return 70;
    case SectionKind::drop:
        return 95;
    case SectionKind::solo:
        return 65;
    case SectionKind::head:
        return 70;
    case SectionKind::aSection:
        return 60;
    case SectionKind::bSection:
        return 55;
    case SectionKind::cSection:
        return 50;
    case SectionKind::outro:
        return 30;
    }
    return 50;
}

/// The shared anchor: every section opens and closes on the home chord, and
/// the chord before the final tonic is a cadence (V7, or IV if it already was).
auto anchorSection(const Progression &in, const Key &key) -> Progression {
    std::vector<ChordEvent> events(in.events().begin(), in.events().end());
    if (events.empty()) {
        return in;
    }
    const auto tonic = key.tonic();
    const auto tonicQuality =
        key.mode() == music::Mode::major ? ChordQuality::major7 : ChordQuality::minor7;

    if (events.front().chord.root() != tonic) {
        events.front().chord = Chord{tonic, tonicQuality};
        events.front().voicing = std::nullopt;
    }
    if (events.back().chord.root() != tonic) {
        events.back().chord = Chord{tonic, tonicQuality};
        events.back().voicing = std::nullopt;
    }
    if (events.size() >= 2) {
        auto &penultimate = events[events.size() - 2];
        const auto degree = key.degree_of(penultimate.chord.root());
        if (degree != 5 && degree != 4) {
            penultimate.chord =
                Chord{music::transpose_pitch_class(tonic, 7), ChordQuality::dominant7};
            penultimate.voicing = std::nullopt;
        }
    }

    return Progression{key, std::move(events)};
}

} // namespace

auto Song::totalBars() const noexcept -> int {
    int total = 0;
    for (const auto &part : parts) {
        total += part.progression.bars();
    }
    return total;
}

auto defaultSongSections() -> std::vector<SectionKind> {
    return {SectionKind::intro,     SectionKind::verse,  SectionKind::preChorus,
            SectionKind::chorus,    SectionKind::verse,  SectionKind::preChorus,
            SectionKind::chorus,    SectionKind::bridge, SectionKind::outro};
}

auto buildSong(const SongOptions &options) -> Song {
    Song song;
    song.key = options.key;

    const int bars = std::max(1, options.barsPerSection);
    const auto sections = defaultSongSections();

    for (std::size_t index = 0; index < sections.size(); ++index) {
        const auto energy = energyFor(sections[index]);

        GenerateOptions generate;
        generate.key = options.key;
        generate.blend = options.blend;
        generate.bars = bars;
        // Each section gets its own stream, but all of them derive from the
        // song seed, so the song is one deterministic unit.
        generate.seed = options.seed + 0x9E3779B97F4A7C15ULL * (index + 1);
        generate.extensionScale = 0.5 + static_cast<double>(energy) / 100.0;
        generate.upperStackScale = 0.4 + static_cast<double>(energy) / 100.0;
        generate.swingFloor = 0.1;

        auto team = options.team;
        team.seed = generate.seed ^ 0xA5A5A5A5ULL;

        const auto generated = generateProgression(generate);
        const auto revised = runAgentTeam(generated.progression, team);
        song.parts.push_back(
            SongPart{sections[index], anchorSection(revised.progression, options.key)});
    }

    return song;
}

} // namespace smokin::harmony
