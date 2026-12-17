// VST3 entry for Overlay 80: one opk::vst3::OpkVst3Processor around the
// Overlay80Plugin exported from src/Overlay80Plugin.h.

#include <memory>

#include "Overlay80Plugin.h"
#include "OpkVst3Processor.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createOverlay80Vst3(void*)
{
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<Overlay80Plugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0xA091D22C, 0x2DA33EFB, 0x15410DDB, 0x3C581293),
           Steinberg::PClassInfo::kManyInstances,
           kVstAudioEffectClass,
           "Overlay 80",
           0,
           Steinberg::Vst::PlugType::kInstrumentSynth,
           OPK_VERSION_STRING,
           kVstVersionString,
           opk::plugins::createOverlay80Vst3)

END_FACTORY
