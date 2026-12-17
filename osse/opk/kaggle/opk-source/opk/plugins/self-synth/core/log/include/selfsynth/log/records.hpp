#pragma once

#include "selfsynth/generator/preset.hpp"
#include "selfsynth/music/progression.hpp"
#include "selfsynth/taste/feedback.hpp"
#include "selfsynth/taste/taste.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::log {

/// One logged progression: the exact result plus everything needed to
/// regenerate it. `seed` is the generation seed actually used, which may differ
/// from the session seed after retries.
struct StoredProgression {
    int ordinal{0};
    music::Progression progression;
    std::uint64_t seed{0};
    bool kept{false};
    bool pinned{false};

    friend auto operator==(const StoredProgression &,
                           const StoredProgression &) noexcept -> bool = default;
};

/// The complete state of a session: inputs, outputs and user actions. Saving and
/// reloading this record must be lossless (PLAN.md §3, Phase 5 exit gate).
struct SessionRecord {
    std::string id;
    std::uint64_t seed{0};
    music::Key key{music::PitchClass::c, music::Mode::major};
    generator::Preset preset;
    taste::TasteBias taste;
    std::vector<StoredProgression> progressions;
    std::vector<taste::FeedbackEvent> feedback;

    friend auto operator==(const SessionRecord &, const SessionRecord &) noexcept -> bool = default;
};

/// Stable, inspectable JSON (schema version 1) used for export/import and for
/// the database columns that hold the preset and taste blobs.
[[nodiscard]] auto to_json(const SessionRecord &record) -> std::string;
[[nodiscard]] auto from_json(std::string_view text) -> std::optional<SessionRecord>;

[[nodiscard]] auto encode_preset(const generator::Preset &preset) -> std::string;
[[nodiscard]] auto decode_preset(std::string_view text) -> std::optional<generator::Preset>;
[[nodiscard]] auto encode_taste(const taste::TasteBias &taste) -> std::string;
[[nodiscard]] auto decode_taste(std::string_view text) -> std::optional<taste::TasteBias>;

} // namespace selfsynth::log
