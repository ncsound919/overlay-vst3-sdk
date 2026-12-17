#include "selfsynth/music/motif.hpp"

#include <algorithm>
#include <cstddef>
#include <span>

namespace selfsynth::music {

auto Motif::from_events(std::span<const MotifEvent> events) -> std::optional<Motif> {
    if (events.empty() || events.size() > static_cast<std::size_t>(max_events)) {
        return std::nullopt;
    }

    Motif result;
    for (const auto &event : events) {
        if (event.step < 0 || event.step > 15 || event.length < 1 || event.length > 16 ||
            event.velocity < 0.05F || event.velocity > 1.0F) {
            return std::nullopt;
        }
        result.events_[static_cast<std::size_t>(result.count_)] = event;
        result.count_ += 1;
    }
    return result;
}

auto transform_motif(const Motif &motif, MotifTransform transform,
                     int parameter) noexcept -> Motif {
    const auto source = motif.events();
    std::array<MotifEvent, Motif::max_events> transformed{};
    const auto count = source.size();

    for (std::size_t index = 0; index < count; ++index) {
        const auto source_index =
            transform == MotifTransform::retrograde ? count - 1 - index : index;
        auto event = source[source_index];

        switch (transform) {
        case MotifTransform::identity:
            break;
        case MotifTransform::transpose:
            event.degree += parameter;
            break;
        case MotifTransform::invert:
            event.degree = 2 * parameter - event.degree;
            break;
        case MotifTransform::retrograde:
            event.step = 15 - event.step;
            break;
        case MotifTransform::augment:
            event.step = std::min(15, event.step * 2);
            event.length = std::min(16, event.length * 2);
            break;
        case MotifTransform::diminish:
            event.step /= 2;
            event.length = std::max(1, event.length / 2);
            break;
        case MotifTransform::shift: {
            const auto moved = static_cast<long long>(event.step) + parameter;
            event.step = static_cast<int>(std::clamp(moved, 0LL, 15LL));
            break;
        }
        }

        transformed[index] = event;
    }

    const auto result = Motif::from_events(std::span<const MotifEvent>{transformed.data(), count});
    return result.value_or(motif);
}

} // namespace selfsynth::music
