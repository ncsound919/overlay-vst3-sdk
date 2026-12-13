#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::engine {

/// Role of a file inside a drum library. The engine's four drum voices are the
/// first four; the remaining roles let the browser and future kits address the
/// rest of a user's sample library without loading it.
enum class DrumRole : std::uint8_t {
    kick = 0,
    snare,
    hat,
    clap,
    tom,
    percussion,
    fx,
    loop,
    unknown,
};

inline constexpr std::uint8_t drum_role_count = 9;

[[nodiscard]] auto drum_role_name(DrumRole role) -> std::string_view;
[[nodiscard]] auto parse_drum_role(std::string_view text) -> std::optional<DrumRole>;

/// One inspected sample. `relative_path` is slash-separated and resolved
/// against `DrumManifest::root`; no audio is ever embedded in the manifest.
struct DrumManifestEntry {
    std::string library;
    std::string relative_path;
    DrumRole role{DrumRole::unknown};
    std::uint64_t bytes{0};

    friend auto operator==(const DrumManifestEntry &,
                           const DrumManifestEntry &) noexcept -> bool = default;
};

/// A user-local drum library index. The manifest is deliberately plain TSV so it
/// can be diffed and inspected; the WAVs themselves stay outside the repository.
struct DrumManifest {
    std::string root;
    std::vector<DrumManifestEntry> entries;

    friend auto operator==(const DrumManifest &, const DrumManifest &) noexcept -> bool = default;
};

/// Parses the TSV produced by `serialise_drum_manifest` (and by the
/// `selfsynth_scan_drums` tool). Returns `nullopt` on malformed input so a
/// corrupt index never silently loads the wrong samples.
[[nodiscard]] auto parse_drum_manifest(std::string_view text) -> std::optional<DrumManifest>;

/// Stable TSV form with a leading version comment, a `root` line and a column
/// header. Entries are written in the order they are stored.
[[nodiscard]] auto serialise_drum_manifest(const DrumManifest &manifest) -> std::string;

/// First entry with `role`, or nullptr. The scanner sorts entries, so this is
/// deterministic across runs and machines.
[[nodiscard]] auto find_drum_sample(const DrumManifest &manifest,
                                    DrumRole role) noexcept -> const DrumManifestEntry *;

[[nodiscard]] auto drum_sample_count(const DrumManifest &manifest,
                                     DrumRole role) noexcept -> std::size_t;

} // namespace selfsynth::engine
