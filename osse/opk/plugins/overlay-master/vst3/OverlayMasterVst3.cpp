// VST3 entry for Overlay Master. Follows the `opk new` template.

#include <memory>

#include "OpkVst3Processor.h"
#include "OverlayMasterPlugin.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createOverlayMasterVst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<OverlayMasterPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0x4D617374, 0x30A17C2E, 0x9B4D6E18, 0x52C8F0A3),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Overlay Master",
           0,
           Steinberg::Vst::PlugType::kFx,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createOverlayMasterVst3)

END_FACTORY
