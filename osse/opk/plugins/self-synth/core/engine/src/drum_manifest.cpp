#include "selfsynth/engine/drum_manifest.hpp"

#include <array>
#include <charconv>
#include <string>
#include <string_view>
#include <system_error>

namespace selfsynth::engine {
namespace {

constexpr std::array<std::string_view, drum_role_count> role_names{
    "kick", "snare", "hat", "clap", "tom", "percussion", "fx", "loop", "unknown"};

constexpr std::string_view root_prefix{"root\t"};
constexpr std::string_view column_header{"library\tpath\trole\tbytes"};

[[nodiscard]] auto strip_carriage_return(std::string_view line) noexcept -> std::string_view {
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    return line;
}

[[nodiscard]] auto parse_bytes(std::string_view text, std::uint64_t &value) noexcept -> bool {
    if (text.empty()) {
        return false;
    }
    const auto *first = text.data();
    const auto *last = text.data() + text.size();
    const auto result = std::from_chars(first, last, value);
    return result.ec == std::errc{} && result.ptr == last;
}

} // namespace

auto drum_role_name(DrumRole role) -> std::string_view {
    const auto index = static_cast<std::size_t>(role);
    if (index >= role_names.size()) {
        return "unknown";
    }
    return role_names[index];
}

auto parse_drum_role(std::string_view text) -> std::optional<DrumRole> {
    for (std::size_t index = 0; index < role_names.size(); ++index) {
        if (role_names[index] == text) {
            return static_cast<DrumRole>(index);
        }
    }
    return std::nullopt;
}

auto parse_drum_manifest(std::string_view text) -> std::optional<DrumManifest> {
    DrumManifest manifest;
    bool saw_root = false;
    bool saw_columns = false;

    std::size_t position = 0;
    while (position < text.size()) {
        const auto newline = text.find('\n', position);
        const auto end = newline == std::string_view::npos ? text.size() : newline;
        const auto line = strip_carriage_return(text.substr(position, end - position));
        position = newline == std::string_view::npos ? text.size() : newline + 1;

        if (line.empty() || line.front() == '#') {
            continue;
        }
        if (line.starts_with(root_prefix)) {
            manifest.root = std::string{line.substr(root_prefix.size())};
            saw_root = true;
            continue;
        }
        if (line == column_header) {
            saw_columns = true;
            continue;
        }

        const auto first = line.find('\t');
        const auto second =
            first == std::string_view::npos ? std::string_view::npos : line.find('\t', first + 1);
        const auto third =
            second == std::string_view::npos ? std::string_view::npos : line.find('\t', second + 1);
        if (first == std::string_view::npos || second == std::string_view::npos ||
            third == std::string_view::npos) {
            return std::nullopt;
        }

        const auto library = line.substr(0, first);
        const auto path = line.substr(first + 1, second - first - 1);
        const auto role_text = line.substr(second + 1, third - second - 1);
        const auto bytes_text = line.substr(third + 1);
        if (library.empty() || path.empty()) {
            return std::nullopt;
        }

        const auto role = parse_drum_role(role_text);
        if (!role.has_value()) {
            return std::nullopt;
        }

        std::uint64_t bytes = 0;
        if (!parse_bytes(bytes_text, bytes)) {
            return std::nullopt;
        }

        manifest.entries.push_back(
            DrumManifestEntry{std::string{library}, std::string{path}, *role, bytes});
    }

    if (!saw_root || !saw_columns) {
        return std::nullopt;
    }
    return manifest;
}

auto serialise_drum_manifest(const DrumManifest &manifest) -> std::string {
    std::string result;
    result.reserve(64 + manifest.entries.size() * 96);
    result.append("# selfsynth drum manifest v1\n");
    result.append(root_prefix);
    result.append(manifest.root);
    result.push_back('\n');
    result.append(column_header);
    result.push_back('\n');

    for (const auto &entry : manifest.entries) {
        result.append(entry.library);
        result.push_back('\t');
        result.append(entry.relative_path);
        result.push_back('\t');
        result.append(drum_role_name(entry.role));
        result.push_back('\t');
        result.append(std::to_string(entry.bytes));
        result.push_back('\n');
    }
    return result;
}

auto find_drum_sample(const DrumManifest &manifest,
                      DrumRole role) noexcept -> const DrumManifestEntry * {
    for (const auto &entry : manifest.entries) {
        if (entry.role == role) {
            return &entry;
        }
    }
    return nullptr;
}

auto drum_sample_count(const DrumManifest &manifest, DrumRole role) noexcept -> std::size_t {
    std::size_t count = 0;
    for (const auto &entry : manifest.entries) {
        if (entry.role == role) {
            ++count;
        }
    }
    return count;
}

} // namespace selfsynth::engine
