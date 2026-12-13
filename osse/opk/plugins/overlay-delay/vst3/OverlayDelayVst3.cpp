// VST3 entry for Overlay Delay. Follows the `opk new` template.

#include <memory>

#include "OpkVst3Processor.h"
#include "OverlayDelayPlugin.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createOverlayDelayVst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<OverlayDelayPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0x44656C61, 0x9B31F0C2, 0x8E47A5D6, 0x3C2B1904),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Overlay Delay",
           0,
           Steinberg::Vst::PlugType::kFx,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createOverlayDelayVst3)

END_FACTORY
