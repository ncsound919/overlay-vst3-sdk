#include "DelaySection.h"

#include "delay/OverlayDelayPlugin.h"

namespace opk::space {

struct DelaySection::Impl {
    opk::plugins::OverlayDelayPlugin plugin;
};

DelaySection::DelaySection() : impl_(std::make_unique<Impl>()) {}
DelaySection::~DelaySection() = default;

void DelaySection::prepare(double sampleRate, int maxBlockSize) {
    impl_->plugin.prepare(PrepareContext{sampleRate, maxBlockSize});
}

void DelaySection::reset() { impl_->plugin.reset(); }

void DelaySection::setParamValue(ParamIndex index, float plainValue) noexcept {
    impl_->plugin.paramChanged(index, plainValue);
}

float DelaySection::paramValue(ParamIndex index) const noexcept {
    return impl_->plugin.paramValue(index);
}

ParamIndex DelaySection::paramIndex(std::string_view id) const noexcept {
    return impl_->plugin.params().find(id);
}

void DelaySection::process(const ProcessContext& context, float* left, float* right,
                           int frames) noexcept {
    float* channels[2] = {left, right};
    const AudioBlock block{channels, right != nullptr ? 2 : 1, frames};
    impl_->plugin.process(context, block, {});
}

int DelaySection::latencySamples() const noexcept { return impl_->plugin.latencySamples(); }

float DelaySection::meterValue(std::string_view id) const noexcept {
    const MeterIndex index = impl_->plugin.meters().find(id);
    return index == kInvalidMeter ? 0.0f : impl_->plugin.meters().value(index);
}

void DelaySection::saveState(StateWriter& writer) const { impl_->plugin.saveState(writer); }

bool DelaySection::loadState(StateReader& reader) { return impl_->plugin.loadState(reader); }

std::string DelaySection::uiStateJson() { return impl_->plugin.uiStateJson(); }

std::string DelaySection::uiAction(std::string_view actionId, std::string_view payload) {
    return impl_->plugin.uiAction(actionId, payload);
}

} // namespace opk::space
