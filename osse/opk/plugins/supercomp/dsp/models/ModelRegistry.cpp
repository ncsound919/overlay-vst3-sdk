#include "ModelRegistry.h"

#include "Ua1176Model.h"
#include "La2aModel.h"
#include "La3aModel.h"
#include "Cl1bModel.h"
#include "Fairchild670Model.h"
#include "ManleyVariMuModel.h"
#include "SslGBusModel.h"
#include "Dbx160Model.h"
#include "Api2500Model.h"
#include "Neve33609Model.h"

#include <iterator>
#include <stdexcept>

namespace supercomp::dsp {

namespace {
ModelSpec makeSpec(ModelId id, GainReductionType grt, const char* name, bool usesInputAsThreshold,
                   bool supportsOversampling = false) {
    return {id, grt, name, usesInputAsThreshold, supportsOversampling};
}
} // namespace

const ModelSpec& defaultModelSpec(ModelId id) noexcept {
    static const ModelSpec specs[] = {
        makeSpec(ModelId::Ua1176,       GainReductionType::FetVvr,      "1176",   true,  true),
        makeSpec(ModelId::La2a,         GainReductionType::OptoLdr,     "2A",     true,  true),
        makeSpec(ModelId::La3a,         GainReductionType::OptoLdr,     "3A",     true),
        makeSpec(ModelId::Cl1b,         GainReductionType::OptoLdr,     "1B",     false),
        makeSpec(ModelId::Fairchild670, GainReductionType::VariMu,      "670",    true),
        makeSpec(ModelId::ManleyVariMu, GainReductionType::VariMu,      "Mu",     false),
        makeSpec(ModelId::SslGBus,      GainReductionType::Vca,         "SGB",    false),
        makeSpec(ModelId::Dbx160,       GainReductionType::Vca,         "160",    false),
        makeSpec(ModelId::Api2500,      GainReductionType::Vca,         "2500",   false),
        makeSpec(ModelId::Neve33609,    GainReductionType::DiodeBridge, "33609",  false), // LOCKED
    };
    const int idx = static_cast<int>(id);
    if (idx >= 0 && idx < static_cast<int>(std::size(specs))) return specs[idx];
    return specs[0];
}

ModelRegistry::ModelRegistry() {
    registerFactory(ModelId::Ua1176,       [] { return std::make_unique<Ua1176Model>(); });
    registerFactory(ModelId::La2a,         [] { return std::make_unique<La2aModel>(); });
    registerFactory(ModelId::La3a,         [] { return std::make_unique<La3aModel>(); });
    registerFactory(ModelId::Cl1b,         [] { return std::make_unique<Cl1bModel>(); });
    registerFactory(ModelId::Fairchild670, [] { return std::make_unique<Fairchild670Model>(); });
    registerFactory(ModelId::ManleyVariMu, [] { return std::make_unique<ManleyVariMuModel>(); });
    registerFactory(ModelId::SslGBus,      [] { return std::make_unique<SslGBusModel>(); });
    registerFactory(ModelId::Dbx160,       [] { return std::make_unique<Dbx160Model>(); });
    registerFactory(ModelId::Api2500,      [] { return std::make_unique<Api2500Model>(); });
    registerFactory(ModelId::Neve33609,    [] { return std::make_unique<Neve33609Model>(); });
}

void ModelRegistry::registerFactory(ModelId id, Factory f) {
    const int key = static_cast<int>(id);
    factories_[key] = std::move(f);
    specs_[key] = defaultModelSpec(id);
}

std::unique_ptr<ICompressorModel> ModelRegistry::create(ModelId id) const {
    auto it = factories_.find(static_cast<int>(id));
    if (it == factories_.end()) return nullptr;
    return it->second();
}

const ModelSpec& ModelRegistry::spec(ModelId id) const {
    auto it = specs_.find(static_cast<int>(id));
    if (it == specs_.end()) return defaultModelSpec(id);
    return it->second;
}

} // namespace supercomp::dsp
