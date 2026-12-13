#include "selfsynth/engine/part.hpp"

namespace selfsynth::engine {

auto parse_part(std::string_view name) noexcept -> std::optional<PartId> {
    for (const auto part : all_parts) {
        if (part_name(part) == name) {
            return part;
        }
    }
    return std::nullopt;
}

auto part_sounds(PartId part) noexcept -> std::span<const SoundDescriptor> {
    const auto offset = static_cast<std::size_t>(static_cast<int>(part)) *
                        static_cast<std::size_t>(sounds_per_part);
    return std::span<const SoundDescriptor>(sound_catalog.data() + offset,
                                            static_cast<std::size_t>(sounds_per_part));
}

auto default_sound(PartId part) noexcept -> const SoundDescriptor & {
    return part_sounds(part).front();
}

auto find_sound(PartId part, std::string_view id) noexcept -> const SoundDescriptor * {
    for (const auto &sound : part_sounds(part)) {
        if (sound.id == id) {
            return &sound;
        }
    }
    for (const auto &sound : extended_sound_catalog) {
        if (sound.id == id) {
            return &sound;
        }
    }
    return nullptr;
}

auto sound_index(PartId part, std::string_view id) noexcept -> int {
    const auto sounds = part_sounds(part);
    for (std::size_t index = 0; index < sounds.size(); ++index) {
        if (sounds[index].id == id) {
            return static_cast<int>(index);
        }
    }
    for (std::size_t index = 0; index < extended_sound_catalog.size(); ++index) {
        if (extended_sound_catalog[index].id == id) {
            return static_cast<int>(sounds.size() + index);
        }
    }
    return -1;
}

} // namespace selfsynth::engine
