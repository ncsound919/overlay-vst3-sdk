#pragma once

#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/model.hpp"
#include "selfsynth/generator/vocabulary.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace selfsynth::generator {

/// An ONNX Runtime symbolic chord model runner.
///
/// Implements `IModel` over an ONNX exported model. Evaluates token sequence logits.
/// If no model file is loaded or initialization fails, it safely delegates to the
/// deterministic `FunctionalHarmonyModel`.
class OnnxModel final : public IModel {
  public:
    OnnxModel();
    explicit OnnxModel(const std::filesystem::path &path);
    ~OnnxModel() override;

    OnnxModel(const OnnxModel &) = delete;
    auto operator=(const OnnxModel &) -> OnnxModel & = delete;
    OnnxModel(OnnxModel &&) noexcept;
    auto operator=(OnnxModel &&) noexcept -> OnnxModel &;

    /// Attempts to load an ONNX chord model from disk.
    auto load(const std::filesystem::path &path) -> bool;

    [[nodiscard]] auto is_loaded() const noexcept -> bool;
    [[nodiscard]] auto id() const noexcept -> std::string_view override;
    [[nodiscard]] auto vocabulary_size() const noexcept -> std::size_t override;

    /// Evaluates logits for the next chord token given `input`.
    void logits(const ModelInput &input, std::span<float> out) const override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    FunctionalHarmonyModel fallback_{};
};

} // namespace selfsynth::generator
