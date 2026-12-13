#include "OpkParameter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>

#include "pluginterfaces/base/ustring.h"

namespace opk::vst3 {
namespace {

void assignAscii(Steinberg::Vst::TChar* destination, std::size_t capacity, std::string_view text) {
    Steinberg::UString(destination, static_cast<Steinberg::int32>(capacity))
        .fromAscii(text.data(), static_cast<Steinberg::int32>(text.size()));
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
    const float plain = meta_.denormalise(static_cast<float>(normalized));
    char text[64] = {};
    if (meta_.unit.empty()) {
        std::snprintf(text, sizeof(text), "%.2f", plain);
    } else {
        std::snprintf(text, sizeof(text), "%.2f %.*s", plain, static_cast<int>(meta_.unit.size()),
                      meta_.unit.data());
    }
    // String128 parameters decay to TChar*; the capacity is the fixed 128.
    assignAscii(string, 128, text);
}

bool OpkParameter::fromString(const Steinberg::Vst::TChar* string,
                              Steinberg::Vst::ParamValue& normalized) const {
    Steinberg::UString wrapper(const_cast<Steinberg::Vst::TChar*>(string), -1);
    double parsed = 0.0;
    if (!wrapper.scanFloat(parsed)) return false;
    normalized = meta_.normalise(static_cast<float>(parsed));
    return true;
}

Steinberg::Vst::ParamValue OpkParameter::toPlain(Steinberg::Vst::ParamValue normalized) const {
    return meta_.denormalise(static_cast<float>(normalized));
}

Steinberg::Vst::ParamValue OpkParameter::toNormalized(Steinberg::Vst::ParamValue plain) const {
    return meta_.normalise(static_cast<float>(plain));
}

} // namespace opk::vst3
