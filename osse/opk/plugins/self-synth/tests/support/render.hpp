#pragma once

#include "selfsynth/engine/engine.hpp"
#include "selfsynth/music/theory.hpp"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace selfsynth::test_support {

struct StereoClip {
    std::vector<float> left;
    std::vector<float> right;

    friend auto operator==(const StereoClip &, const StereoClip &) noexcept -> bool = default;
};

/// Renders a voiced progression through the engine with fixed settings. Used to
/// prove that a reloaded session reproduces bit-identical audio.
inline auto render_progression(const music::Progression &progression,
                               int frames = 12000) -> StereoClip {
    if (progression.events().empty()) {
        throw std::runtime_error{"cannot render an empty progression"};
    }

    engine::Engine audio{engine::EngineConfig{48000.0, 8, 55}};
    audio.set_master_gain(0.6F);
    for (const auto &event : progression.events()) {
        const auto voicing =
            event.voicing.has_value() ? event.voicing : music::chord_to_notes(event.chord, 48);
        if (!voicing.has_value()) {
            throw std::runtime_error{"cannot voice chord in progression"};
        }
        for (const auto note : voicing->notes()) {
            audio.note_on(note.midi(), 0.6F);
        }
    }

    StereoClip clip;
    clip.left.resize(static_cast<std::size_t>(frames));
    clip.right.resize(static_cast<std::size_t>(frames));
    constexpr int block_size = 128;
    for (int offset = 0; offset < frames; offset += block_size) {
        const auto count = std::min(block_size, frames - offset);
        audio.render(clip.left.data() + offset, clip.right.data() + offset, count);
    }
    return clip;
}

} // namespace selfsynth::test_support
