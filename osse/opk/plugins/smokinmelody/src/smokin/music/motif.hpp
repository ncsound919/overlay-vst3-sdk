#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace smokin::music {

/// One monophonic motif event on the 16th grid. `degree` is an index into the
/// chord tones available to the arranger; negative values are allowed after an
/// inversion and are normalised by the renderer.
struct MotifEvent {
    int step{0};
    int degree{0};
    int length{1};
    float velocity{0.6F};

    friend auto operator==(const MotifEvent &, const MotifEvent &) noexcept -> bool = default;
};

/// A small fixed-capacity motif. Building one never allocates, so the
/// arranger can use it in a render path.
class Motif {
  public:
    static constexpr int max_events = 8;

    [[nodiscard]] static auto
    from_events(std::span<const MotifEvent> events) -> std::optional<Motif>;

    [[nodiscard]] auto events() const noexcept -> std::span<const MotifEvent> {
        return {events_.data(), static_cast<std::size_t>(count_)};
    }
    [[nodiscard]] auto size() const noexcept -> std::size_t {
        return static_cast<std::size_t>(count_);
    }
    [[nodiscard]] auto empty() const noexcept -> bool { return count_ == 0; }

  private:
    std::array<MotifEvent, max_events> events_{};
    int count_{0};
};

enum class MotifTransform : std::uint8_t {
    identity = 0,
    transpose,
    invert,
    retrograde,
    augment,
    diminish,
    shift,
};

/// Applies one deterministic transformation. `parameter` is a degree offset for
/// transpose, an axis for invert, and a step offset for shift; it is ignored by
/// the other operations. Invalid transformations fall back to the input rather
/// than producing an unusable motif.
[[nodiscard]] auto transform_motif(const Motif &motif, MotifTransform transform,
                                   int parameter = 0) noexcept -> Motif;

/// A named motif cell from the shared library. The degree field indexes the
/// chord tones of whatever chord the arranger is on, so one cell works over
/// every progression.
struct LibraryMotif {
    std::string_view id;
    std::string_view name;
    Motif motif;
};

inline constexpr int motifLibraryCount = 12;

/// Wraps out-of-range indices.
[[nodiscard]] auto libraryMotif(int index) noexcept -> const LibraryMotif &;
[[nodiscard]] auto findLibraryMotif(std::string_view id) noexcept -> std::optional<int>;

} // namespace smokin::music
