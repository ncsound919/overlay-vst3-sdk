#include "opk/params.h"

namespace opk {
namespace {
const ParamInfo kEmptyInfo{};
} // namespace

ParamIndex ParamRegistry::add(const ParamInfo& info) noexcept {
    if (count_ >= kMaxParams) return kInvalidParam;
    if (info.id.empty()) return kInvalidParam;
    if (find(info.id) != kInvalidParam) return kInvalidParam;

    infos_[count_] = info;
    ids_[count_] = info.stableId();
    return count_++;
}

void ParamRegistry::clear() noexcept {
    count_ = 0;
}

const ParamInfo& ParamRegistry::info(ParamIndex index) const noexcept {
    return (index >= 0 && index < count_) ? infos_[index] : kEmptyInfo;
}

std::uint64_t ParamRegistry::stableId(ParamIndex index) const noexcept {
    return (index >= 0 && index < count_) ? ids_[index] : 0ull;
}

ParamIndex ParamRegistry::find(std::string_view id) const noexcept {
    const std::uint64_t wanted = stableParamId(id);
    return find(wanted);
}

ParamIndex ParamRegistry::find(std::uint64_t stableId) const noexcept {
    for (int i = 0; i < count_; ++i) {
        if (ids_[i] == stableId) return i;
    }
    return kInvalidParam;
}

float ParamRegistry::normalise(ParamIndex index, float plain) const noexcept {
    return info(index).normalise(plain);
}

float ParamRegistry::denormalise(ParamIndex index, float normalised) const noexcept {
    return info(index).denormalise(normalised);
}

} // namespace opk
