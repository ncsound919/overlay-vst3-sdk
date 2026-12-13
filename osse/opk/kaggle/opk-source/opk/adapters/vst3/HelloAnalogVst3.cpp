// VST3 entry point for the HelloAnalog example. One factory, one class.
// The OPK adapter does the work; this file only supplies identity.

#include <cstddef>
#include <memory>

#include "HelloAnalog.h"
#include "OpkVst3Processor.h"
#include "Vst3ParamId.h"
#include "opk/version.h"
#include "opk_params.generated.h"
#include "public.sdk/source/main/pluginfactory.h"

namespace {

// The TypeScript generator and this adapter must agree on every VST3 ID.
constexpr bool vst3IdsMatchGenerated()
{
    for (std::size_t i = 0; i < opk::generated::kHelloAnalogParams.size(); ++i) {
        if (opk::vst3::vst3ParamId(opk::generated::kHelloAnalogParams[i].id)
            != opk::generated::kHelloAnalogVst3Ids[i]) {
            return false;
        }
    }
    return true;
}
static_assert(vst3IdsMatchGenerated(), "VST3 parameter IDs drifted from params.json");

} // namespace

namespace opk::examples {

Steinberg::FUnknown* createHelloAnalogVst3(void*) {
    return static_cast<Steinberg::Vst::IAudioProcessor*>(
        new opk::vst3::OpkVst3Processor(std::make_unique<HelloAnalog>()));
}

} // namespace opk::examples

BEGIN_FACTORY_DEF("Overlay", "", "")

// 4F504B01-4865-6C6C-6F41-6E616C6F6731: "OPK HelloAnalog". Permanent.
DEF_CLASS2(INLINE_UID(0x4F504B01, 0x48656C6C, 0x6F416E61, 0x6C6F6731),
           Steinberg::PClassInfo::kManyInstances, kVstAudioEffectClass, "Hello Analog",
           0, // single-component plugin, not distributable
           Steinberg::Vst::PlugType::kFx, OPK_VERSION_STRING, kVstVersionString,
           opk::examples::createHelloAnalogVst3)

END_FACTORY
