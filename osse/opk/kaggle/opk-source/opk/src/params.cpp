#include "opk/params.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace opk {
namespace {
const ParamInfo kEmptyInfo{};

// SplitMix64 finalizer: spreads the FNV-1a bits before masking to a slot.
std::uint32_t slotFor(std::uint64_t stableId) noexcept {
    std::uint64_t h = stableId;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    return static_cast<std::uint32_t>(h) & (ParamRegistry::kHashSlots - 1);
}

std::size_t copyText(char* buffer, std::size_t capacity, std::string_view text) noexcept {
    if (buffer == nullptr || capacity == 0) return 0;
    const std::size_t n = text.size() < capacity - 1 ? text.size() : capacity - 1;
    for (std::size_t i = 0; i < n; ++i) buffer[i] = text[i];
    buffer[n] = '\0';
    return n;
}

int choiceCount(std::string_view choices) noexcept {
    if (choices.empty()) return 0;
    int count = 1;
    for (char c : choices) {
        if (c == '|') ++count;
    }
    return count;
}

std::string_view choiceAt(std::string_view choices, int index) noexcept {
    int current = 0;
    std::size_t start = 0;
    while (start <= choices.size()) {
        const std::size_t bar = choices.find('|', start);
        const std::size_t end = bar == std::string_view::npos ? choices.size() : bar;
        if (current == index) return choices.substr(start, end - start);
        if (bar == std::string_view::npos) break;
        start = bar + 1;
        ++current;
    }
    return {};
}

std::string_view trim(std::string_view text) noexcept {
    std::size_t begin = 0;
    std::size_t end = text.size();
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (begin < end && space(text[begin])) ++begin;
    while (end > begin && space(text[end - 1])) --end;
    return text.substr(begin, end - begin);
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto ca = static_cast<unsigned char>(a[i]);
        const auto cb = static_cast<unsigned char>(b[i]);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}
} // namespace

std::size_t ParamInfo::formatValue(float value, char* buffer, std::size_t capacity) const noexcept {
    if (buffer == nullptr || capacity == 0) return 0;
    const float v = clamp(value);

    if (kind == synth_foundation::ParamKind::Bool) {
        return copyText(buffer, capacity, v >= 0.5f ? "On" : "Off");
    }
    if (kind == synth_foundation::ParamKind::Choice && !choices.empty()) {
        int index = static_cast<int>(std::lround(v - min));
        if (index < 0) index = 0;
        const int count = choiceCount(choices);
        if (index >= count) index = count - 1;
        return copyText(buffer, capacity, choiceAt(choices, index));
    }

    char number[32] = {};
    if (kind == synth_foundation::ParamKind::Int) {
        std::snprintf(number, sizeof(number), "%.0f", static_cast<double>(v));
    } else {
        std::snprintf(number, sizeof(number), "%.2f", static_cast<double>(v));
    }

    char text[64] = {};
    if (unit.empty()) {
        std::snprintf(text, sizeof(text), "%s", number);
    } else {
        std::snprintf(text, sizeof(text), "%s %.*s", number, static_cast<int>(unit.size()),
                      unit.data());
    }
    return copyText(buffer, capacity, text);
}

bool ParamInfo::parseValue(std::string_view text, float& value) const noexcept {
    const std::string_view t = trim(text);
    if (t.empty()) return false;

    if (kind == synth_foundation::ParamKind::Bool) {
        if (equalsIgnoreCase(t, "on") || equalsIgnoreCase(t, "true") || equalsIgnoreCase(t, "yes")) {
            value = clamp(1.0f);
            return true;
        }
        if (equalsIgnoreCase(t, "off") || equalsIgnoreCase(t, "false") || equalsIgnoreCase(t, "no")) {
            value = clamp(0.0f);
            return true;
        }
    }
    if (kind == synth_foundation::ParamKind::Choice && !choices.empty()) {
        const int count = choiceCount(choices);
        for (int i = 0; i < count; ++i) {
            if (equalsIgnoreCase(t, choiceAt(choices, i))) {
                value = clamp(min + static_cast<float>(i));
                return true;
            }
        }
    }

    // A number with an optional unit suffix ("440 Hz"): copy into a bounded,
    // terminated buffer and let strtof stop at the suffix.
    char buffer[64] = {};
    const std::size_t n = t.size() < sizeof(buffer) - 1 ? t.size() : sizeof(buffer) - 1;
    for (std::size_t i = 0; i < n; ++i) buffer[i] = t[i];
    char* end = nullptr;
    const float parsed = std::strtof(buffer, &end);
    if (end == buffer) return false;
    const bool stepped = kind == synth_foundation::ParamKind::Int ||
                         kind == synth_foundation::ParamKind::Choice;
    value = clamp(stepped ? std::round(parsed) : parsed);
    return true;
}

ParamIndex ParamRegistry::add(const ParamInfo& info) noexcept {
    if (count_ >= kMaxParams) return kInvalidParam;
    if (info.id.empty()) return kInvalidParam;
    if (find(info.id) != kInvalidParam) return kInvalidParam;

    const std::uint64_t stableId = info.stableId();
    std::uint32_t slot = slotFor(stableId);
    while (index_[slot] != 0) slot = (slot + 1) & (kHashSlots - 1);

    infos_[count_] = info;
    ids_[count_] = stableId;
    index_[slot] = count_ + 1;
    return count_++;
}

void ParamRegistry::clear() noexcept {
    count_ = 0;
    for (auto& entry : index_) entry = 0;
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
    std::uint32_t slot = slotFor(stableId);
    for (std::uint32_t probe = 0; probe < kHashSlots; ++probe) {
        const std::int32_t entry = index_[slot];
        if (entry == 0) return kInvalidParam;
        const ParamIndex i = entry - 1;
        if (ids_[i] == stableId) return i;
        slot = (slot + 1) & (kHashSlots - 1);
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
