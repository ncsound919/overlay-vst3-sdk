#pragma once

#include "selfsynth/music/chord.hpp"
#include "selfsynth/music/key.hpp"
#include "selfsynth/music/voicing.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace selfsynth::music {

/// One chord occupying a whole number of bars. Bars keep the format stable and
/// avoid floating-point durations leaking into seeded output. The optional
/// voicing is materialised by the harness when absent.
struct ChordEvent {
    Chord chord;
    int bars{1};
    std::optional<Voicing> voicing;

    friend auto operator==(const ChordEvent &, const ChordEvent &) noexcept -> bool = default;
};

/// A progression in a key. Invariants are checked at construction:
/// at least one event, every event spans at least one bar.
class Progression {
  public:
    Progression(Key key, std::vector<ChordEvent> events);

    [[nodiscard]] auto key() const noexcept -> Key { return key_; }
    [[nodiscard]] auto events() const noexcept -> std::span<const ChordEvent> { return events_; }
    [[nodiscard]] auto bars() const noexcept -> int;

    friend auto operator==(const Progression &, const Progression &) noexcept -> bool = default;

  private:
    Key key_;
    std::vector<ChordEvent> events_;
};

} // namespace selfsynth::music
