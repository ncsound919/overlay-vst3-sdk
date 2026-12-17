#include "OpkParameter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>

#include "pluginterfaces/base/ustring.h"

namespace opk::vst3 {
namespace {

void assignAscii(Steinberg::Vst::TChar* destination, std::size_t capacity, std::string_view text) {
    if (destination == nullptr || capacity == 0) return;
    // UString::fromAscii only null-terminates at the end of the destination
    // buffer, so a host reading title/units/min/max sees the old bytes after
    // the text. Clear first, then copy the text.
    std::fill_n(destination, capacity, Steinberg::Vst::TChar{0});
    const std::size_t count = std::min(text.size(), capacity - 1);
    Steinberg::UString(destination, static_cast<Steinberg::int32>(capacity))
        .fromAscii(text.data(), static_cast<Steinberg::int32>(count));
    destination[count] = 0;
}

} // namespace

OpkParameter::OpkParameter(const opk::ParamInfo& meta, Steinberg::Vst::ParamID id) noexcept
    : meta_(meta) {
    info.id = id;
    info.flags = meta.automatable ? Steinberg::Vst::ParameterInfo::kCanAutomate : 0;
    info.unitId = Steinberg::Vst::kRootUnitId;
    info.defaultNormalizedValue = meta.normalise(meta.defaultValue);

    switch (meta.kind) {
    case synth_foundation::ParamKind::Bool:
        info.stepCount = 1;
        break;
    case synth_foundation::ParamKind::Choice:
    case synth_foundation::ParamKind::Int:
        info.stepCount = std::max(1, static_cast<int>(std::lround(meta.max - meta.min)));
        break;
    case synth_foundation::ParamKind::Continuous:
    default:
        info.stepCount = Steinberg::Vst::kStepCountContinuous;
        break;
    }

    setPrecision(2);
    assignAscii(info.title, USTRINGSIZE(info.title), meta.name);
    assignAscii(info.shortTitle, USTRINGSIZE(info.shortTitle), meta.name);
    assignAscii(info.units, USTRINGSIZE(info.units), meta.unit);
    setNormalized(info.defaultNormalizedValue);
}

void OpkParameter::toString(Steinberg::Vst::ParamValue normalized,
                            Steinberg::Vst::String128 string) const {
    char text[128] = {};
    meta_.formatValue(meta_.denormalise(static_cast<float>(normalized)), text, sizeof(text));
    // String128 parameters decay to TChar*; the capacity is the fixed 128.
    assignAscii(string, 128, text);
}

bool OpkParameter::fromString(const Steinberg::Vst::TChar* string,
                              Steinberg::Vst::ParamValue& normalized) const {
    char text[128] = {};
    Steinberg::UString(const_cast<Steinberg::Vst::TChar*>(string), -1)
        .toAscii(text, static_cast<Steinberg::int32>(sizeof(text)));
    float value = 0.0f;
    if (!meta_.parseValue(text, value)) return false;
    normalized = meta_.normalise(value);
    return true;
}

Steinberg::Vst::ParamValue OpkParameter::toPlain(Steinberg::Vst::ParamValue normalized) const {
    return meta_.denormalise(static_cast<float>(normalized));
}

Steinberg::Vst::ParamValue OpkParameter::toNormalized(Steinberg::Vst::ParamValue plain) const {
    return meta_.normalise(static_cast<float>(plain));
}

} // namespace opk::vst3
