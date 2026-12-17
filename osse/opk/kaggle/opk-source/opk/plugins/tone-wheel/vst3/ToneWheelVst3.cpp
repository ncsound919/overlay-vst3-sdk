// VST3 entry for Tone Wheel, the OPK SDK example tone shaper.

#include <memory>

#include "ToneWheelPlugin.h"
#include "OpkVst3Processor.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createToneWheelVst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<ToneWheelPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0xD9B3FB11, 0x8AE1E958, 0x2CBFE4E7, 0xE393EA30),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Tone Wheel",
           0,
           Steinberg::Vst::PlugType::kFx,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createToneWheelVst3)

END_FACTORY
