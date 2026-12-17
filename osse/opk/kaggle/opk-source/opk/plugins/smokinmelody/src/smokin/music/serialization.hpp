#pragma once

#include "smokin/music/progression.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace smokin::music {

/// Stable, human-inspectable progression format. The first line is a version
/// marker so future formats can be migrated rather than guessed at.
///
///     smokin.progression.v1
///     key=C:major
///     event=Cmaj7:2
///     event=Am7:2
///
[[nodiscard]] auto serialize(const Progression &progression) -> std::string;

/// Parses the format produced by `serialize`; returns `std::nullopt` on any
/// malformed or invariant-violating input.
[[nodiscard]] auto deserialize(std::string_view text) -> std::optional<Progression>;

} // namespace smokin::music
