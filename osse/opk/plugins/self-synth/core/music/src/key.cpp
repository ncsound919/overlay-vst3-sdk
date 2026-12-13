#include "selfsynth/music/key.hpp"

#include <array>
#include <string>

namespace selfsynth::music {
namespace {

constexpr std::array<std::string_view, mode_count> mode_names{
    "major", "naturalMinor", "harmonicMinor", "melodicMinor", "dorian", "mixolydian",
};

constexpr std::array<int, 7> major_scale{0, 2, 4, 5, 7, 9, 11};
constexpr std::array<int, 7> natural_minor_scale{0, 2, 3, 5, 7, 8, 10};
constexpr std::array<int, 7> harmonic_minor_scale{0, 2, 3, 5, 7, 8, 11};
constexpr std::array<int, 7> melodic_minor_scale{0, 2, 3, 5, 7, 9, 11};
constexpr std::array<int, 7> dorian_scale{0, 2, 3, 5, 7, 9, 10};
constexpr std::array<int, 7> mixolydian_scale{0, 2, 4, 5, 7, 9, 10};

} // namespace

auto mode_name(Mode mode) -> std::string_view {
    return mode_names[static_cast<std::size_t>(mode)];
}

auto parse_mode(std::string_view text) -> std::optional<Mode> {
    for (std::size_t index = 0; index < mode_names.size(); ++index) {
        if (mode_names[index] == text) {
            return static_cast<Mode>(index);
        }
    }
    return std::nullopt;
}

auto scale_intervals(Mode mode) noexcept -> std::span<const int> {
    switch (mode) {
    case Mode::major:
        return major_scale;
    case Mode::naturalMinor:
        return natural_minor_scale;
    case Mode::harmonicMinor:
        return harmonic_minor_scale;
    case Mode::melodicMinor:
        return melodic_minor_scale;
    case Mode::dorian:
        return dorian_scale;
    case Mode::mixolydian:
        return mixolydian_scale;
    }
    return major_scale;
}

auto Key::contains(PitchClass pitch_class) const noexcept -> bool {
    const auto relative = (static_cast<int>(pitch_class) - static_cast<int>(tonic_) + 12) % 12;
    for (const auto interval : scale_intervals(mode_)) {
        if (relative == interval) {
            return true;
        }
    }
    return false;
}

auto Key::degree_of(PitchClass pitch_class) const noexcept -> int {
    const auto relative = (static_cast<int>(pitch_class) - static_cast<int>(tonic_) + 12) % 12;
    const auto intervals = scale_intervals(mode_);
    for (std::size_t index = 0; index < intervals.size(); ++index) {
        if (relative == intervals[index]) {
            return static_cast<int>(index) + 1;
        }
    }
    return 0;
}

auto Key::to_string() const -> std::string {
    std::string result{pitch_class_name(tonic_)};
    result.push_back(':');
    result.append(mode_name(mode_));
    return result;
}

auto parse_key(std::string_view text) -> std::optional<Key> {
    const auto separator = text.find(':');
    if (separator == std::string_view::npos) {
        return std::nullopt;
    }

    const auto tonic = parse_pitch_class(text.substr(0, separator));
    const auto mode = parse_mode(text.substr(separator + 1));
    if (!tonic.has_value() || !mode.has_value()) {
        return std::nullopt;
    }
    return Key{*tonic, *mode};
}

} // namespace selfsynth::music
