// VST3 entry for Beasty.

#include <memory>

#include "BeastyPlugin.h"
#include "OpkVst3Processor.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createBeastyVst3(void*) {
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<BeastyPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0x1F4A7C29, 0xE85B4D63, 0xA9172F0C, 0x5D6E8B34),
           Steinberg::PClassInfo::kManyInstances, kVstAudioEffectClass, "Beasty", 0,
           Steinberg::Vst::PlugType::kInstrumentSynth, OPK_VERSION_STRING, kVstVersionString,
           opk::plugins::createBeastyVst3)

END_FACTORY
