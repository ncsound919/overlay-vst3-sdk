#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::music {

/// Structural role of a song section. Covers modern pop/EDM vocabulary and the
/// letter sections used by jazz forms.
enum class SectionKind : std::uint8_t {
    intro = 0,
    verse,
    preChorus,
    chorus,
    postChorus,
    bridge,
    breakdown,
    build,
    drop,
    solo,
    head,
    aSection,
    bSection,
    cSection,
    outro,
};

inline constexpr std::uint8_t section_kind_count = 15;

[[nodiscard]] auto section_kind_name(SectionKind kind) -> std::string_view;

/// One contiguous span of bars. `energy` is a 0-100 arrangement hint, not audio
/// gain: the engine still owns the actual dynamics.
struct Section {
    SectionKind kind{SectionKind::verse};
    int bars{8};
    int energy{50};
};

/// A named, ordered song form. Every factory below is deterministic and uses no
/// allocation outside construction.
class SongForm {
  public:
    SongForm(std::string name, std::vector<Section> sections);

    [[nodiscard]] auto name() const noexcept -> const std::string & { return name_; }
    [[nodiscard]] auto sections() const noexcept -> std::span<const Section> { return sections_; }

    [[nodiscard]] auto total_bars() const noexcept -> int;

    /// Zero-based index of the section containing `bar`, or `nullopt` outside the
    /// form.
    [[nodiscard]] auto section_at_bar(int bar) const noexcept -> std::optional<std::size_t>;

    /// Arrangement hint for `bar`, or `nullopt` outside the form.
    [[nodiscard]] auto energy_at_bar(int bar) const noexcept -> std::optional<int>;

    /// First bar of the section at `index`, or `nullopt` when out of range.
    [[nodiscard]] auto bar_of_section(std::size_t index) const noexcept -> std::optional<int>;

  private:
    std::string name_;
    std::vector<Section> sections_;
};

/// Modern pop: intro, two verse/pre-chorus/chorus cycles, bridge, build, final
/// chorus and outro.
[[nodiscard]] auto pop_form() -> SongForm;

/// 32-bar jazz standard form: A A B A, eight bars per section.
[[nodiscard]] auto aaba_form() -> SongForm;

/// Twelve-bar blues laid out as head, two solo choruses, head.
[[nodiscard]] auto twelve_bar_blues_form() -> SongForm;

/// 32-bar rhythm changes: A A B A.
[[nodiscard]] auto rhythm_changes_form() -> SongForm;

/// Modern electronic form built around two drops.
[[nodiscard]] auto edm_form() -> SongForm;

} // namespace selfsynth::music
