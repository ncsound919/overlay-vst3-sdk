#pragma once

#include <cstdint>
#include <string_view>

#include "opk/params.h"

namespace opk::vst3 {

// VST3 ParamIDs use the shared OPK wire identity, so a parameter has the same
// 32-bit id in VST3 and CLAP.
constexpr std::uint32_t vst3ParamId(std::string_view id) noexcept
{
    return opk::paramWireId(id);
}

} // namespace opk::vst3
