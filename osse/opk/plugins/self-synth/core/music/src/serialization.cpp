#include "selfsynth/music/serialization.hpp"

#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace selfsynth::music {
namespace {

constexpr std::string_view header{"selfsynth.progression.v1"};

[[nodiscard]] auto trim_carriage_return(std::string_view line) noexcept -> std::string_view {
    if (!line.empty() && line.back() == '\r') {
        line.remove_suffix(1);
    }
    return line;
}

[[nodiscard]] auto parse_bars(std::string_view text) -> std::optional<int> {
    if (text.empty()) {
        return std::nullopt;
    }
    int value = 0;
    const auto *begin = text.data();
    const auto *end = begin + text.size();
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end || value < 1) {
        return std::nullopt;
    }
    return value;
}

} // namespace

auto serialize(const Progression &progression) -> std::string {
    std::string result{header};
    result.push_back('\n');
    result.append("key=");
    result.append(progression.key().to_string());
    result.push_back('\n');
    for (const auto &event : progression.events()) {
        result.append("event=");
        result.append(event.chord.symbol());
        result.push_back(':');
        result.append(std::to_string(event.bars));
        if (event.voicing.has_value()) {
            result.push_back(':');
            bool first = true;
            for (const auto note : event.voicing->notes()) {
                if (!first) {
                    result.push_back(',');
                }
                first = false;
                result.append(std::to_string(note.midi()));
            }
        }
        result.push_back('\n');
    }
    return result;
}

auto deserialize(std::string_view text) -> std::optional<Progression> {
    std::optional<Key> key;
    std::vector<ChordEvent> events;

    std::size_t position = 0;
    bool first_line = true;

    while (position < text.size()) {
        const auto line_end = text.find('\n', position);
        const auto raw_line =
            text.substr(position, line_end == std::string_view::npos ? std::string_view::npos
                                                                     : line_end - position);
        const auto line = trim_carriage_return(raw_line);
        position = line_end == std::string_view::npos ? text.size() : line_end + 1;

        if (first_line) {
            if (line != header) {
                return std::nullopt;
            }
            first_line = false;
            continue;
        }

        if (line.empty()) {
            continue;
        }

        if (line.starts_with("key=")) {
            if (key.has_value()) {
                return std::nullopt;
            }
            key = parse_key(line.substr(4));
            if (!key.has_value()) {
                return std::nullopt;
            }
            continue;
        }

        if (line.starts_with("event=")) {
            const auto body = line.substr(6);
            const auto bars_separator = body.find(':');
            if (bars_separator == std::string_view::npos) {
                return std::nullopt;
            }
            const auto chord = parse_chord(body.substr(0, bars_separator));
            const auto after_bars = body.substr(bars_separator + 1);
            const auto notes_separator = after_bars.find(':');

            const auto bars_text = notes_separator == std::string_view::npos
                                       ? after_bars
                                       : after_bars.substr(0, notes_separator);
            const auto bars = parse_bars(bars_text);
            if (!chord.has_value() || !bars.has_value()) {
                return std::nullopt;
            }

            std::optional<Voicing> voicing;
            if (notes_separator != std::string_view::npos) {
                const auto notes_text = after_bars.substr(notes_separator + 1);
                if (notes_text.empty()) {
                    return std::nullopt;
                }
                std::vector<Note> notes;
                std::size_t offset = 0;
                while (offset <= notes_text.size()) {
                    const auto comma = notes_text.find(',', offset);
                    const auto token = comma == std::string_view::npos
                                           ? notes_text.substr(offset)
                                           : notes_text.substr(offset, comma - offset);
                    if (token.empty()) {
                        return std::nullopt;
                    }
                    int midi = 0;
                    const auto *begin = token.data();
                    const auto *end = begin + token.size();
                    const auto parsed = std::from_chars(begin, end, midi);
                    if (parsed.ec != std::errc{} || parsed.ptr != end) {
                        return std::nullopt;
                    }
                    const auto note = Note::from_midi(midi);
                    if (!note.has_value()) {
                        return std::nullopt;
                    }
                    notes.push_back(*note);
                    if (comma == std::string_view::npos) {
                        break;
                    }
                    offset = comma + 1;
                }
                voicing = Voicing::from_notes(std::move(notes));
                if (!voicing.has_value()) {
                    return std::nullopt;
                }
            }

            events.push_back(ChordEvent{*chord, *bars, voicing});
            continue;
        }

        return std::nullopt;
    }

    if (!key.has_value() || events.empty()) {
        return std::nullopt;
    }

    return Progression{*key, std::move(events)};
}

} // namespace selfsynth::music
