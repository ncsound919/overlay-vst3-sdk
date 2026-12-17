#pragma once

#include "selfsynth/music/progression.hpp"
#include "selfsynth/music/voicing.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::harness {

/// Musical constraints shared by every rule. Packs may widen or narrow these
/// through their own rulesets, but the universal base uses them directly.
struct Context {
    int lowest_midi{48};
    int highest_midi{84};
    int max_voice_leading_distance{12};
    int max_bars{16};
    /// Empty means "all qualities are allowed".
    std::span<const music::ChordQuality> allowed_qualities{};
    /// Chord roots (and slash basses) permitted even when outside the key.
    /// Empty keeps the strict universal key rule. Jazz callers fill this with
    /// the chromatic roots used by secondary dominants, tritone substitutions
    /// and backdoor bVII chords.
    std::span<const music::PitchClass> allowed_chromatic_roots{};
};

enum class ViolationCode {
    key_membership,
    register_range,
    register_span,
    voice_leading,
    chord_quality,
    length,
};

struct Violation {
    ViolationCode code;
    std::size_t event_index;
    std::string detail;
};

struct ValidationResult {
    std::vector<Violation> violations;

    [[nodiscard]] auto ok() const noexcept -> bool { return violations.empty(); }
};

/// A single deterministic check. Repairs mutate the working copy and report
/// whether anything changed; a rule that cannot repair must return false so the
/// harness can stop instead of looping.
class IRule {
  public:
    virtual ~IRule() = default;

    [[nodiscard]] virtual auto id() const noexcept -> std::string_view = 0;
    virtual void validate(const music::Progression &progression, const Context &context,
                          std::vector<Violation> &violations) const = 0;
    virtual auto repair(music::Key &key, std::vector<music::ChordEvent> &events,
                        const Context &context) const -> bool = 0;
};

/// The safety net between generation and the engine. Validation is
/// deterministic; repair runs a bounded, cycle-safe fixed-point loop.
class Harness {
  public:
    explicit Harness(Context context, std::vector<std::unique_ptr<IRule>> rules);

    /// Key, register, voice-leading, chord-quality and length rules.
    [[nodiscard]] static auto universal(Context context = {}) -> Harness;

    [[nodiscard]] auto validate(const music::Progression &progression) const -> ValidationResult;

    /// Returns a valid progression, or `std::nullopt` when the input cannot be
    /// repaired within the deterministic iteration bound.
    [[nodiscard]] auto
    repair(const music::Progression &progression) const -> std::optional<music::Progression>;

    [[nodiscard]] auto context() const noexcept -> const Context & { return context_; }

  private:
    Context context_;
    std::vector<std::unique_ptr<IRule>> rules_;
};

} // namespace selfsynth::harness
