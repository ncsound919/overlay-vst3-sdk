// VST3 entry for KR-106.

#include <memory>

#include "Kr106Plugin.h"
#include "OpkVst3Processor.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createKr106Vst3(void*) {
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<Kr106Plugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0x7A3C91D4, 0x2B6E4F08, 0xC1D5A923, 0x6E8B4F12),
           Steinberg::PClassInfo::kManyInstances, kVstAudioEffectClass, "KR-106", 0,
           Steinberg::Vst::PlugType::kInstrumentSynth, OPK_VERSION_STRING, kVstVersionString,
           opk::plugins::createKr106Vst3)

END_FACTORY
