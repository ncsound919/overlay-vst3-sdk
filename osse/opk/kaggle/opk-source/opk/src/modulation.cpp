#include "opk/modulation.h"

#include <algorithm>
#include <array>

#include "opk/plugin.h"

namespace opk {
namespace {
const ModSourceInfo kEmptySource{};
} // namespace

int ModMatrix::addSource(const ModSourceInfo& info) noexcept {
    if (sourceCount_ >= kMaxSources) return -1;
    if (info.id.empty()) return -1;
    for (int i = 0; i < sourceCount_; ++i) {
        if (sources_[static_cast<std::size_t>(i)].id == info.id) return -1;
    }
    sources_[static_cast<std::size_t>(sourceCount_)] = info;
    values_[static_cast<std::size_t>(sourceCount_)] = 0.0f;
    return sourceCount_++;
}

int ModMatrix::addRoute(const ModRoute& route) noexcept {
    if (routeCount_ >= kMaxRoutes) return -1;
    if (route.source < 0 || route.source >= sourceCount_) return -1;
    if (route.target < 0) return -1;
    routes_[static_cast<std::size_t>(routeCount_)] = route;
    return routeCount_++;
}

void ModMatrix::clearRoutes() noexcept {
    for (auto& route : routes_) route = ModRoute{};
    routeCount_ = 0;
}

const ModSourceInfo& ModMatrix::sourceInfo(int index) const noexcept {
    return (index >= 0 && index < sourceCount_) ? sources_[static_cast<std::size_t>(index)]
                                               : kEmptySource;
}

void ModMatrix::setSourceValue(int index, float value) noexcept {
    if (index < 0 || index >= sourceCount_) return;
    const ModSourceInfo& info = sources_[static_cast<std::size_t>(index)];
    values_[static_cast<std::size_t>(index)] = info.bipolar
                                                  ? (value < -1.0f ? -1.0f : (value > 1.0f ? 1.0f : value))
                                                  : (value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value));
}

float ModMatrix::sourceValue(int index) const noexcept {
    return (index >= 0 && index < sourceCount_) ? values_[static_cast<std::size_t>(index)] : 0.0f;
}

synth_foundation::Lfo* ModMatrix::lfo(int index) noexcept {
    if (index < 0 || index >= sourceCount_) return nullptr;
    if (sources_[static_cast<std::size_t>(index)].kind != ModSourceKind::Lfo) return nullptr;
    return &lfos_[static_cast<std::size_t>(index)];
}

void ModMatrix::tick(int frames, double sampleRate) noexcept {
    if (frames <= 0) return;
    for (int i = 0; i < sourceCount_; ++i) {
        if (sources_[static_cast<std::size_t>(i)].kind != ModSourceKind::Lfo) continue;
        synth_foundation::Lfo& oscillator = lfos_[static_cast<std::size_t>(i)];
        oscillator.setSampleRate(sampleRate);
        float value = 0.0f;
        for (int n = 0; n < frames; ++n) value = oscillator.next();
        values_[static_cast<std::size_t>(i)] = value;
    }
}

void ModMatrix::process(float* offsets, int paramCount) const noexcept {
    if (offsets == nullptr || paramCount <= 0) return;
    for (int i = 0; i < paramCount; ++i) offsets[i] = 0.0f;
    for (int r = 0; r < routeCount_; ++r) {
        const ModRoute& route = routes_[static_cast<std::size_t>(r)];
        if (!route.enabled || route.depth == 0.0f) continue;
        if (route.source < 0 || route.source >= sourceCount_) continue;
        if (route.target < 0 || route.target >= paramCount) continue;
        offsets[route.target] +=
            values_[static_cast<std::size_t>(route.source)] * route.depth;
    }
}

void applyModulation(Plugin& plugin, EventList& events, int frames,
                     double sampleRate) noexcept {
    ModMatrix* matrix = plugin.modulation();
    if (matrix == nullptr) return;

    matrix->tick(frames, sampleRate);

    std::array<float, kMaxParams> offsets{};
    const ParamRegistry& params = plugin.params();
    const int count = params.size();
    matrix->process(offsets.data(), count);
    for (int i = 0; i < count; ++i) {
        const float offset = offsets[static_cast<std::size_t>(i)];
        if (offset == 0.0f) continue;
        const ParamInfo& meta = params.info(i);
        const float base = meta.normalise(plugin.paramValue(i));
        Event event;
        event.type = EventType::ParamValue;
        event.sampleOffset = 0;
        event.param = i;
        event.value = std::clamp(base + offset, 0.0f, 1.0f);
        events.add(event);
    }
}

} // namespace opk
