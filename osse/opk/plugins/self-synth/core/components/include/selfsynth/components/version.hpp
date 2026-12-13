#pragma once

#include <compare>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::components {

/// Semantic version used by component manifests. Pre-release/build metadata is
/// intentionally rejected: the marketplace only ships release versions, and
/// keeping the grammar small keeps dependency resolution unambiguous.
struct Version {
    int major{0};
    int minor{0};
    int patch{0};

    [[nodiscard]] static auto parse(std::string_view text) -> std::optional<Version>;
    [[nodiscard]] auto to_string() const -> std::string;
    [[nodiscard]] auto compare(const Version &other) const noexcept -> int;

    friend auto operator==(const Version &, const Version &) noexcept -> bool = default;
    friend auto operator<=>(const Version &, const Version &) noexcept = default;
};

/// A conjunction of comparators: `>=1.0.0 <2.0.0`, `^1.2.3`, `~1.2`, or `*`.
class VersionRange {
  public:
    enum class Op { equal, greater, greater_equal, less, less_equal };

    struct Comparator {
        Op op{Op::greater_equal};
        Version version{};

        friend auto operator==(const Comparator &, const Comparator &) noexcept -> bool = default;
    };

    [[nodiscard]] static auto parse(std::string_view text) -> std::optional<VersionRange>;

    [[nodiscard]] auto contains(const Version &version) const noexcept -> bool;

    /// Canonical text form; comparators are expanded (`^1.2.3` becomes
    /// `>=1.2.3 <2.0.0`).
    [[nodiscard]] auto to_string() const -> std::string;

    friend auto operator==(const VersionRange &, const VersionRange &) noexcept -> bool = default;

  private:
    std::vector<Comparator> comparators_{};
};

} // namespace selfsynth::components
