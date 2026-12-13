#pragma once

#include <cstdint>
#include <string_view>

#include "Vst3ParamId.h"
#include "opk/params.h"
#include "public.sdk/source/vst/vstparameters.h"

namespace opk::vst3 {

// Bridges one OPK parameter into VST3's parameter model: normalized <-> plain
// conversion and host-readable text.
class OpkParameter final : public Steinberg::Vst::Parameter {
  public:
    OpkParameter(const opk::ParamInfo& meta, Steinberg::Vst::ParamID id) noexcept;

    void toString(Steinberg::Vst::ParamValue normalized,
                  Steinberg::Vst::String128 string) const override;
    bool fromString(const Steinberg::Vst::TChar* string,
                    Steinberg::Vst::ParamValue& normalized) const override;
    Steinberg::Vst::ParamValue toPlain(Steinberg::Vst::ParamValue normalized) const override;
    Steinberg::Vst::ParamValue toNormalized(Steinberg::Vst::ParamValue plain) const override;

  private:
    opk::ParamInfo meta_;
};

} // namespace opk::vst3
