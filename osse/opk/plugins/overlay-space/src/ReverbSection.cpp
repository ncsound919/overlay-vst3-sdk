#include "ReverbSection.h"

#include "reverb/OverlayReverbPlugin.h"

namespace opk::space {

struct ReverbSection::Impl {
    opk::plugins::OverlayReverbPlugin plugin;
};

ReverbSection::ReverbSection() : impl_(std::make_unique<Impl>()) {}
ReverbSection::~ReverbSection() = default;

void ReverbSection::prepare(double sampleRate, int maxBlockSize) {
    impl_->plugin.prepare(PrepareContext{sampleRate, maxBlockSize});
}

void ReverbSection::reset() { impl_->plugin.reset(); }

void ReverbSection::setParamValue(ParamIndex index, float plainValue) noexcept {
    impl_->plugin.paramChanged(index, plainValue);
}

float ReverbSection::paramValue(ParamIndex index) const noexcept {
    return impl_->plugin.paramValue(index);
}

ParamIndex ReverbSection::paramIndex(std::string_view id) const noexcept {
    return impl_->plugin.params().find(id);
}

void ReverbSection::process(const ProcessContext& context, float* left, float* right,
                            int frames) noexcept {
    float* channels[2] = {left, right};
    const AudioBlock block{channels, right != nullptr ? 2 : 1, frames};
    impl_->plugin.process(context, block, {});
}

int ReverbSection::latencySamples() const noexcept { return impl_->plugin.latencySamples(); }

float ReverbSection::meterValue(std::string_view id) const noexcept {
    const MeterIndex index = impl_->plugin.meters().find(id);
    return index == kInvalidMeter ? 0.0f : impl_->plugin.meters().value(index);
}

ResponseCurve* ReverbSection::response() noexcept { return impl_->plugin.response(); }

void ReverbSection::saveState(StateWriter& writer) const { impl_->plugin.saveState(writer); }

bool ReverbSection::loadState(StateReader& reader) { return impl_->plugin.loadState(reader); }

std::string ReverbSection::uiStateJson() { return impl_->plugin.uiStateJson(); }

std::string ReverbSection::uiAction(std::string_view actionId, std::string_view payload) {
    return impl_->plugin.uiAction(actionId, payload);
}

} // namespace opk::space
