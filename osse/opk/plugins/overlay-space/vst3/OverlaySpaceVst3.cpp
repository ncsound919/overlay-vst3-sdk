// VST3 entry for Overlay Space.

#include <memory>

#include "OverlaySpacePlugin.h"
#include "OpkVst3Processor.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createOverlaySpaceVst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<OverlaySpacePlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0x7A3C11E4, 0x9D5B4A21, 0xB6E08C33, 0x5F2D9047),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Overlay Space",
           0,
           Steinberg::Vst::PlugType::kFx,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createOverlaySpaceVst3)

END_FACTORY
