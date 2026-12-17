#include "selfsynth/music/progression.hpp"

#include <stdexcept>
#include <utility>

namespace selfsynth::music {

Progression::Progression(Key key, std::vector<ChordEvent> events)
    : key_(key), events_(std::move(events)) {
    if (events_.empty()) {
        throw std::invalid_argument{"progression must contain at least one event"};
    }
    for (const auto &event : events_) {
        if (event.bars < 1) {
            throw std::invalid_argument{"chord event must span at least one bar"};
        }
        if (event.voicing.has_value() && event.voicing->empty()) {
            throw std::invalid_argument{"chord event voicing must not be empty"};
        }
    }
}

auto Progression::bars() const noexcept -> int {
    int total = 0;
    for (const auto &event : events_) {
        total += event.bars;
    }
    return total;
}

} // namespace selfsynth::music
