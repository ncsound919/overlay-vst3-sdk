#pragma once

#include "smokin/harmony/agents.hpp"
#include "smokin/harmony/blend.hpp"
#include "smokin/music/form.hpp"
#include "smokin/music/key.hpp"

#include <cstdint>
#include <vector>

namespace smokin::harmony {

/// One section of a generated song. Every part shares the song's key.
struct SongPart {
    music::SectionKind kind{music::SectionKind::verse};
    music::Progression progression;
};

struct Song {
    music::Key key{music::PitchClass::c, music::Mode::major};
    std::vector<SongPart> parts;

    [[nodiscard]] auto totalBars() const noexcept -> int;
};

struct SongOptions {
    music::Key key{music::PitchClass::c, music::Mode::major};
    Blend blend = single(Strain::pop);
    std::uint64_t seed = 1;
    int barsPerSection = 4;
    TeamSettings team{};
};

/// Intro, verse, pre-chorus, chorus, verse, pre-chorus, chorus, bridge, outro.
[[nodiscard]] auto defaultSongSections() -> std::vector<music::SectionKind>;

/// Builds the song: one progression per section, all in the same key, with the
/// section energy shaping the colour. Every section opens and lands on the
/// home chord with a cadence, and the agent team revises each part.
[[nodiscard]] auto buildSong(const SongOptions &options) -> Song;

} // namespace smokin::harmony
