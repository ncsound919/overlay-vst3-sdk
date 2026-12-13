// VST3 entry for 808 Designer.

#include <memory>

#include "Designer808Plugin.h"
#include "OpkVst3Processor.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createDesigner808Vst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<Designer808Plugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0xBB3C1D1A, 0x7D482B5D, 0x219062B9, 0xE6A161CA),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "808 Designer",
           0,
           Steinberg::Vst::PlugType::kInstrumentSynth,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createDesigner808Vst3)

END_FACTORY
