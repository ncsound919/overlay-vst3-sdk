#pragma once

#include "selfsynth/taste/taste.hpp"

namespace selfsynth::session {

/// Port-in blend: `ratio` 0 keeps the fresh prior, 1 adopts the imported profile
/// completely. Every dimension is interpolated independently so a ported session
/// can still drift somewhere new (PLATFORM.md §6).
[[nodiscard]] auto blend_taste(const taste::TasteBias &imported, const taste::TasteBias &fresh,
                               double ratio) noexcept -> taste::TasteBias;

} // namespace selfsynth::session
