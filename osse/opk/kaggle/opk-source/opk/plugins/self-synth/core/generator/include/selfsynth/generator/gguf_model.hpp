#pragma once

#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/model.hpp"
#include "selfsynth/generator/vocabulary.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace selfsynth::generator {

/// A GGUF (llama.cpp / GGML) symbolic chord model runner.
///
/// Implements `IModel` over a GGUF file. Tensors containing chord transition weights,
/// token embeddings, and cadence biases are read directly from the GGUF container.
/// If no model file is loaded or parsing fails, it safely falls back to the deterministic
/// `FunctionalHarmonyModel` so the session never stalls or crashes.
class GgufModel final : public IModel {
  public:
    GgufModel();
    explicit GgufModel(const std::filesystem::path &path);
    ~GgufModel() override;

    GgufModel(const GgufModel &) = delete;
    auto operator=(const GgufModel &) -> GgufModel & = delete;
    GgufModel(GgufModel &&) noexcept;
    auto operator=(GgufModel &&) noexcept -> GgufModel &;

    /// Attempts to load and parse a GGUF chord model from disk.
    /// Returns true on success.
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
