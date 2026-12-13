// VST3 entry for Temporal Delay.

#include <memory>

#include "OpkVst3Processor.h"
#include "TemporalDelayPlugin.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createTemporalDelayVst3(void*) {
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<TemporalDelayPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0x2B7D4E91, 0xC3A54F62, 0x8E1D9075, 0x4A6C2B83),
           Steinberg::PClassInfo::kManyInstances, kVstAudioEffectClass, "Temporal Delay", 0,
           Steinberg::Vst::PlugType::kFx, OPK_VERSION_STRING, kVstVersionString,
           opk::plugins::createTemporalDelayVst3)

END_FACTORY
