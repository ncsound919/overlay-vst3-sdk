#pragma once

#include "../dynamics/ICompressorModel.h"

#include <functional>
#include <memory>
#include <unordered_map>

namespace supercomp::dsp {

struct ModelSpec {
    ModelId id = ModelId::Ua1176;
    GainReductionType gainReductionType = GainReductionType::Vca;
    const char* displayName = "";
    bool usesInputAsThreshold = false;
    bool supportsOversampling = false;
};

class ModelRegistry {
public:
    using Factory = std::function<std::unique_ptr<ICompressorModel>()>;

    ModelRegistry();

    void registerFactory(ModelId id, Factory f);
    [[nodiscard]] std::unique_ptr<ICompressorModel> create(ModelId id) const;
    [[nodiscard]] const ModelSpec& spec(ModelId id) const;

private:
    std::unordered_map<int, Factory> factories_;
    std::unordered_map<int, ModelSpec> specs_;
};

[[nodiscard]] const ModelSpec& defaultModelSpec(ModelId id) noexcept;

} // namespace supercomp::dsp
