// VST3 entry for Percussion. The class ID below is permanent (derived from the
// vendor and plugin slug); the processor is the OPK adapter over
// PercussionPlugin.

#include <memory>

#include "PercussionPlugin.h"
#include "OpkVst3Processor.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createPercussionVst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<PercussionPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0xC66E48E1, 0x3DD0CFAA, 0xB83EFF9F, 0xC8CDD777),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Percussion",
           0,
           Steinberg::Vst::PlugType::kInstrumentSynth,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createPercussionVst3)

END_FACTORY
