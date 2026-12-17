#include "ModelModeTables.h"

#include <initializer_list>
#include <iterator>

namespace supercomp::dsp {

namespace {

ModelControlSet makeSet(std::initializer_list<ModelControlOption> mode,
                        std::initializer_list<ModelControlOption> secondary) {
    ModelControlSet set{};
    int i = 0;
    for (const auto& o : mode) { if (i < 8) set.mode[static_cast<size_t>(i++)] = o; }
    i = 0;
    for (const auto& o : secondary) { if (i < 8) set.secondary[static_cast<size_t>(i++)] = o; }
    return set;
}

int countOptions(const std::array<ModelControlOption, 8>& options) noexcept {
    int n = 0;
    for (const auto& o : options) {
        if (o.token == nullptr || o.token[0] == '\0') break;
        ++n;
    }
    return n;
}

} // namespace

const ModelControlSet& modelControls(ModelId id) noexcept {
    // Keep index-aligned with src/data/models.ts modeOptions/secondaryOptions.
    static const ModelControlSet kSets[] = {
        // ua1176: ratio bank / meter
        makeSet({{"4:1"}, {"8:1"}, {"12:1"}, {"20:1"}, {"ALL"}},
                {{"GR", true}, {"+4", true}, {"+8", true}}),
        // la2a: comp-limit / emphasis
        makeSet({{"COMP"}, {"LIMIT"}},
                {{"FLAT"}, {"HF3"}, {"HF6"}}),
        // la3a: comp-limit / meter
        makeSet({{"COMP"}, {"LIMIT"}},
                {{"GR", true}, {"OUT", true}}),
        // cl1b: timing network / meter
        makeSet({{"MAN"}, {"FIX"}, {"F/M"}},
                {{"COMP", true}, {"OUT", true}, {"IN", true}}),
        // fairchild670: time constants / matrix
        makeSet({{"TC1"}, {"TC2"}, {"TC3"}, {"TC4"}, {"TC5"}, {"TC6"}},
                {{"L/R"}, {"LAT", false, "LAT matrix identical to L/R (P1.6)"},
                 {"VERT"}, {"LAT/VERT"}}),
        // manley_varimu: comp-limit / HP sidechain
        makeSet({{"COMP"}, {"LIMIT"}},
                {{"OUT"}, {"100HZ", false, nullptr, 60.0f}}),
        // ssl_gbus: ratio / release
        makeSet({{"2:1"}, {"4:1"}, {"10:1"}},
                {{"MANUAL"}, {"AUTO"}}),
        // dbx160: knee / detector
        makeSet({{"OVEREASY"}, {"HARD"}},
                {{"RMS"}, {"INFINITY"}}),
        // api2500: thrust / type-knee
        makeSet({{"NORM"}, {"MED"}, {"LOUD"}},
                {{"NEW HARD"}, {"NEW MED"}, {"OLD SOFT"}}),
        // neve33609: section / recovery
        makeSet({{"COMP"}, {"COMP+LIM", false, "limiter only acts on hot peaks; see neve_comp_lim_engages_on_hot_peaks"}},
                {{"MAN"}, {"A1"}, {"A2"}}),
    };
    static_assert(std::size(kSets) == static_cast<size_t>(ModelId::Count), "one control set per model");
    const int idx = static_cast<int>(id);
    if (idx < 0 || idx >= static_cast<int>(std::size(kSets))) return kSets[0];
    return kSets[static_cast<size_t>(idx)];
}

int modeOptionCount(ModelId id) noexcept { return countOptions(modelControls(id).mode); }
int secondaryOptionCount(ModelId id) noexcept { return countOptions(modelControls(id).secondary); }

} // namespace supercomp::dsp
