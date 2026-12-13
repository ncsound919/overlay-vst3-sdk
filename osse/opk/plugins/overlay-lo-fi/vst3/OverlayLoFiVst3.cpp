// VST3 entry for Overlay Lo-Fi. Follows the `opk new` template.

#include <memory>

#include "OpkVst3Processor.h"
#include "OverlayLoFiPlugin.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createOverlayLoFiVst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<OverlayLoFiPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0x4C6F4669, 0x91A24E3B, 0x8C15D7E2, 0x6A3F0B21),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Overlay Lo-Fi",
           0,
           Steinberg::Vst::PlugType::kFx,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createOverlayLoFiVst3)

END_FACTORY
