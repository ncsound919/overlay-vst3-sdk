#pragma once

#include "selfsynth/analysis/features.hpp"

#include <span>
#include <string_view>

namespace selfsynth::analysis {

/// Deinterleaved reference audio. The analyzers read it, never store it.
struct StereoAudio {
    int sample_rate{48000};
    std::span<const float> left{};
    std::span<const float> right{};

    [[nodiscard]] auto frames() const noexcept -> std::size_t { return left.size(); }
};

/// A swappable analyzer (SELF-SYNTH §6). This is the same contract a sandboxed
/// marketplace analyzer implements: given reference audio, return features only.
class IAnalyzer {
  public:
    virtual ~IAnalyzer() = default;

    [[nodiscard]] virtual auto id() const noexcept -> std::string_view = 0;

    /// Returns `valid == false` (rather than throwing) when the input is empty,
    /// too short, or malformed. Feature extraction is deterministic.
    [[nodiscard]] virtual auto analyse(const StereoAudio &audio) const -> AnalysisFeatures = 0;
};

/// The stock analyzer: chroma/key/chord, tempo/groove, spectral balance,
/// dynamics, stereo image and effect signatures over one reference.
class ReferenceAnalyzer final : public IAnalyzer {
  public:
    [[nodiscard]] auto id() const noexcept -> std::string_view override {
        return "selfsynth.analysis.reference";
    }

    [[nodiscard]] auto analyse(const StereoAudio &audio) const -> AnalysisFeatures override;
};

/// Key estimation over a chromagram (Krumhansl-Schmuckler profiles).
[[nodiscard]] auto estimate_key(const ChromaVector &chroma) -> KeyEstimate;

/// Best chord template over a chromagram.
[[nodiscard]] auto estimate_chord(const ChromaVector &chroma) -> ChordEstimate;

/// Tempo, swing and onset density from a mono signal.
[[nodiscard]] auto estimate_tempo(std::span<const float> mono, double sample_rate) -> TempoEstimate;

} // namespace selfsynth::analysis
