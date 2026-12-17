#include "selfsynth/log/records.hpp"

#include "selfsynth/music/serialization.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <utility>

namespace selfsynth::log {
namespace {

using Json = nlohmann::json;

constexpr int format_version = 1;

[[nodiscard]] auto preset_json(const generator::Preset &preset) -> Json {
    Json qualities = Json::array();
    for (const auto quality : preset.qualities) {
        qualities.push_back(std::string{music::chord_quality_suffix(quality)});
    }

    Json node;
    node["bars"] = preset.bars;
    node["phrase_bars"] = preset.phrase_bars;
    node["max_attempts"] = preset.max_attempts;
    node["qualities"] = std::move(qualities);
    return node;
}

[[nodiscard]] auto taste_json(const taste::TasteBias &taste) -> Json {
    Json node;
    node["harmonic_colour"] = taste.harmonic_colour;
    node["root_motion"] = taste.root_motion;
    node["chord_density"] = taste.chord_density;
    node["key_lift"] = taste.key_lift;
    node["swing"] = taste.swing;
    node["brightness"] = taste.brightness;
    node["width"] = taste.width;
    node["temperature"] = taste.temperature;
    return node;
}

[[nodiscard]] auto read_int(const Json &node, const char *key, int minimum,
                            int maximum) -> std::optional<int> {
    const auto iterator = node.find(key);
    if (iterator == node.end() || !iterator->is_number_integer()) {
        return std::nullopt;
    }
    const auto value = iterator->get<long long>();
    if (value < minimum || value > maximum) {
        return std::nullopt;
    }
    return static_cast<int>(value);
}

[[nodiscard]] auto read_uint64(const Json &node, const char *key) -> std::optional<std::uint64_t> {
    const auto iterator = node.find(key);
    if (iterator == node.end()) {
        return std::nullopt;
    }
    if (iterator->is_number_unsigned()) {
        return iterator->get<std::uint64_t>();
    }
    if (iterator->is_number_integer()) {
        const auto value = iterator->get<long long>();
        if (value < 0) {
            return std::nullopt;
        }
        return static_cast<std::uint64_t>(value);
    }
    return std::nullopt;
}

[[nodiscard]] auto read_double(const Json &node, const char *key) -> std::optional<double> {
    const auto iterator = node.find(key);
    if (iterator == node.end() || !iterator->is_number()) {
        return std::nullopt;
    }
    return iterator->get<double>();
}

[[nodiscard]] auto read_bool(const Json &node, const char *key) -> std::optional<bool> {
    const auto iterator = node.find(key);
    if (iterator == node.end() || !iterator->is_boolean()) {
        return std::nullopt;
    }
    return iterator->get<bool>();
}

[[nodiscard]] auto parse_preset(const Json &node) -> std::optional<generator::Preset> {
    if (!node.is_object()) {
        return std::nullopt;
    }
    const auto bars = read_int(node, "bars", 1, 64);
    const auto phrase_bars = read_int(node, "phrase_bars", 1, 64);
    const auto max_attempts = read_int(node, "max_attempts", 1, 16);
    if (!bars.has_value() || !phrase_bars.has_value() || !max_attempts.has_value() ||
        *phrase_bars > *bars) {
        return std::nullopt;
    }

    const auto qualities = node.find("qualities");
    if (qualities == node.end() || !qualities->is_array() || qualities->empty()) {
        return std::nullopt;
    }

    generator::Preset preset;
    preset.bars = *bars;
    preset.phrase_bars = *phrase_bars;
    preset.max_attempts = static_cast<std::uint32_t>(*max_attempts);
    for (const auto &entry : *qualities) {
        if (!entry.is_string()) {
            return std::nullopt;
        }
        const auto quality = music::parse_chord_quality_suffix(entry.get<std::string>());
        if (!quality.has_value()) {
            return std::nullopt;
        }
        preset.qualities.push_back(*quality);
    }
    return preset;
}

[[nodiscard]] auto parse_taste(const Json &node) -> std::optional<taste::TasteBias> {
    if (!node.is_object()) {
        return std::nullopt;
    }

    taste::TasteBias taste;
    const std::pair<const char *, double *> fields[] = {
        {"harmonic_colour", &taste.harmonic_colour},
        {"root_motion", &taste.root_motion},
        {"chord_density", &taste.chord_density},
        {"key_lift", &taste.key_lift},
        {"swing", &taste.swing},
        {"brightness", &taste.brightness},
        {"width", &taste.width},
        {"temperature", &taste.temperature},
    };
    for (const auto &[name, target] : fields) {
        const auto value = read_double(node, name);
        if (!value.has_value()) {
            return std::nullopt;
        }
        *target = *value;
    }
    return taste;
}

} // namespace

auto encode_preset(const generator::Preset &preset) -> std::string {
    return preset_json(preset).dump();
}

auto decode_preset(std::string_view text) -> std::optional<generator::Preset> {
    const auto parsed = Json::parse(std::string{text}, nullptr, false);
    if (parsed.is_discarded()) {
        return std::nullopt;
    }
    return parse_preset(parsed);
}

auto encode_taste(const taste::TasteBias &taste) -> std::string {
    return taste_json(taste).dump();
}

auto decode_taste(std::string_view text) -> std::optional<taste::TasteBias> {
    const auto parsed = Json::parse(std::string{text}, nullptr, false);
    if (parsed.is_discarded()) {
        return std::nullopt;
    }
    return parse_taste(parsed);
}

auto to_json(const SessionRecord &record) -> std::string {
    Json progressions = Json::array();
    for (const auto &stored : record.progressions) {
        Json node;
        node["ordinal"] = stored.ordinal;
        node["seed"] = stored.seed;
        node["kept"] = stored.kept;
        node["pinned"] = stored.pinned;
        node["data"] = music::serialize(stored.progression);
        progressions.push_back(std::move(node));
    }

    Json feedback = Json::array();
    for (const auto &event : record.feedback) {
        Json node;
        node["bar"] = event.bar;
        node["button"] = std::string{taste::button_name(event.button)};
        feedback.push_back(std::move(node));
    }

    Json root;
    root["format"] = format_version;
    root["id"] = record.id;
    root["seed"] = record.seed;
    root["key"] = record.key.to_string();
    root["preset"] = preset_json(record.preset);
    root["taste"] = taste_json(record.taste);
    root["progressions"] = std::move(progressions);
    root["feedback"] = std::move(feedback);
    return root.dump(2);
}

auto from_json(std::string_view text) -> std::optional<SessionRecord> {
    const auto root = Json::parse(std::string{text}, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return std::nullopt;
    }

    const auto format = read_int(root, "format", format_version, format_version);
    if (!format.has_value()) {
        return std::nullopt;
    }

    const auto id = root.find("id");
    if (id == root.end() || !id->is_string() || id->get<std::string>().empty()) {
        return std::nullopt;
    }

    const auto seed = read_uint64(root, "seed");
    if (!seed.has_value()) {
        return std::nullopt;
    }

    const auto key_node = root.find("key");
    if (key_node == root.end() || !key_node->is_string()) {
        return std::nullopt;
    }
    const auto key = music::parse_key(key_node->get<std::string>());
    if (!key.has_value()) {
        return std::nullopt;
    }

    const auto preset_node = root.find("preset");
    if (preset_node == root.end()) {
        return std::nullopt;
    }
    const auto preset = parse_preset(*preset_node);
    if (!preset.has_value()) {
        return std::nullopt;
    }

    const auto taste_node = root.find("taste");
    if (taste_node == root.end()) {
        return std::nullopt;
    }
    const auto taste = parse_taste(*taste_node);
    if (!taste.has_value()) {
        return std::nullopt;
    }

    const auto progressions_node = root.find("progressions");
    if (progressions_node == root.end() || !progressions_node->is_array()) {
        return std::nullopt;
    }

    SessionRecord record;
    record.id = id->get<std::string>();
    record.seed = *seed;
    record.key = *key;
    record.preset = *preset;
    record.taste = *taste;

    std::set<int> ordinals;
    for (const auto &node : *progressions_node) {
        if (!node.is_object()) {
            return std::nullopt;
        }
        const auto ordinal = read_int(node, "ordinal", 0, 1'000'000);
        const auto progression_seed = read_uint64(node, "seed");
        const auto kept = read_bool(node, "kept");
        const auto pinned = read_bool(node, "pinned");
        const auto data = node.find("data");
        if (!ordinal.has_value() || !progression_seed.has_value() || !kept.has_value() ||
            !pinned.has_value() || data == node.end() || !data->is_string()) {
            return std::nullopt;
        }
        if (!ordinals.insert(*ordinal).second) {
            return std::nullopt;
        }
        const auto progression = music::deserialize(data->get<std::string>());
        if (!progression.has_value()) {
            return std::nullopt;
        }
        record.progressions.push_back(
            StoredProgression{*ordinal, *progression, *progression_seed, *kept, *pinned});
    }
    std::sort(record.progressions.begin(), record.progressions.end(),
              [](const StoredProgression &left, const StoredProgression &right) {
                  return left.ordinal < right.ordinal;
              });

    const auto feedback_node = root.find("feedback");
    if (feedback_node == root.end() || !feedback_node->is_array()) {
        return std::nullopt;
    }
    for (const auto &node : *feedback_node) {
        if (!node.is_object()) {
            return std::nullopt;
        }
        const auto bar = read_int(node, "bar", 0, 1'000'000);
        const auto button_text = node.find("button");
        if (!bar.has_value() || button_text == node.end() || !button_text->is_string()) {
            return std::nullopt;
        }
        const auto button = taste::parse_button(button_text->get<std::string>());
        if (!button.has_value()) {
            return std::nullopt;
        }
        record.feedback.push_back(taste::FeedbackEvent{*bar, *button});
    }

    return record;
}

} // namespace selfsynth::log
