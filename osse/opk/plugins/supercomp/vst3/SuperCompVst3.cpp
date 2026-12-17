// VST3 entry for SuperComp on OPK.

#include <memory>

#include "SuperCompPlugin.h"
#include "OpkVst3Processor.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createSuperCompVst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<SuperCompPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("SuperComp", "", "")

// Permanent class ID, unique to this plugin.
DEF_CLASS2(INLINE_UID(0x53554350, 0x7A4C9E21, 0x4B8D6F03, 0xC1A95D37),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "SuperComp",
           0,
           Steinberg::Vst::PlugType::kFx,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createSuperCompVst3)

END_FACTORY
