// VST3 entry for Resonance Piano.

#include <memory>

#include "OpkVst3Processor.h"
#include "ResonancePianoPlugin.h"
#include "opk/version.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace opk::plugins {

Steinberg::FUnknown* createResonancePianoVst3(void*) {
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<ResonancePianoPlugin>()));
}

} // namespace opk::plugins

BEGIN_FACTORY_DEF("Overlay", "", "")

// Permanent class ID, derived from the vendor and plugin slug.
DEF_CLASS2(INLINE_UID(0x4C8E2A11, 0x7D3B4C9A, 0xB2E5F601, 0x8A9D3C47),
           Steinberg::PClassInfo::kManyInstances, kVstAudioEffectClass, "Resonance Piano", 0,
           Steinberg::Vst::PlugType::kInstrumentSynth, OPK_VERSION_STRING, kVstVersionString,
           opk::plugins::createResonancePianoVst3)

END_FACTORY
