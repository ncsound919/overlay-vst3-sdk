#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace selfsynth::analysis {

inline constexpr int chroma_bins = 12;
inline constexpr int quality_count = 21;

/// Number of normalised values in `AnalysisFeatures::vector`, in this order:
/// brightness, low, mid, high, flatness, crest, loudness, width, correlation,
/// balance, reverb, modulation, saturation, tempo, swing, onset density.
/// The layout is part of the profile format and must not be reordered.
inline constexpr int feature_dimensions = 16;

using ChromaVector = std::array<double, chroma_bins>;

/// Krumhansl-Schmuckler key estimate from a chromagram.
struct KeyEstimate {
    int tonic{0};
    bool minor{false};
    /// Difference between the winning and runner-up correlation, 0..1.
    double confidence{0.0};

    [[nodiscard]] auto label() const -> std::string;
    friend auto operator==(const KeyEstimate &, const KeyEstimate &) noexcept -> bool = default;
};

/// Best-matching chord template over the analysed window.
struct ChordEstimate {
    int root{0};
    /// `music::ChordQuality` index.
    int quality{0};
    double confidence{0.0};

    [[nodiscard]] auto label() const -> std::string;
    friend auto operator==(const ChordEstimate &, const ChordEstimate &) noexcept -> bool = default;
};

/// Onset-envelope tempo and groove.
struct TempoEstimate {
    double bpm{0.0};
    double confidence{0.0};
    /// Mean normalised onset flux; a proxy for how hard the beat is marked.
    double beat_strength{0.0};
    /// 0.5 straight, 0.75 heavily shuffled.
    double swing{0.5};
    /// Detected onsets per second.
    double onset_density{0.0};

    friend auto operator==(const TempoEstimate &, const TempoEstimate &) noexcept -> bool = default;
};

/// Energy distribution across the audible range, all fractions 0..1.
struct SpectralBalance {
    double low{0.0};
    double mid{0.0};
    double high{0.0};
    double centroid_hz{0.0};
    double rolloff_hz{0.0};
    /// 0 tonal, 1 noise-like.
    double flatness{0.0};

    friend auto operator==(const SpectralBalance &,
                           const SpectralBalance &) noexcept -> bool = default;
};

struct Dynamics {
    double rms_db{-120.0};
    double peak_db{-120.0};
    double crest_db{0.0};
    /// 10th-to-90th percentile frame RMS difference, dB.
    double dynamic_range_db{0.0};

    friend auto operator==(const Dynamics &, const Dynamics &) noexcept -> bool = default;
};

struct StereoImage {
    /// Side energy as a fraction of total side+mid energy, 0..1.
    double width{0.0};
    /// Pearson correlation of the channels, -1..1.
    double correlation{1.0};
    /// -1 hard left, +1 hard right.
    double balance{0.0};

    friend auto operator==(const StereoImage &, const StereoImage &) noexcept -> bool = default;
};

/// Coarse signatures of processing audible in the reference.
struct EffectSignature {
    /// Late-energy ratio after the loudest event, 0..1.
    double reverb_amount{0.0};
    /// Frame-loudness variation, 0..1.
    double modulation_amount{0.0};
    /// Harmonic energy above the fundamental, 0..1.
    double saturation_amount{0.0};

    friend auto operator==(const EffectSignature &,
                           const EffectSignature &) noexcept -> bool = default;
};

/// Chord-level statistics aggregated over half-bar segments.
struct HarmonicStatistics {
    double chords_per_bar{1.0};
    /// 0 triads, 1 seventh chords, 2 ninths, 3 eleventh/thirteenth colour.
    double mean_extension{0.0};
    /// Mean circular root motion between consecutive segments, semitones.
    double mean_root_motion{0.0};
    /// Fraction of segment boundaries where the estimated key changed, 0..1.
    double modulation_rate{0.0};

    friend auto operator==(const HarmonicStatistics &,
                           const HarmonicStatistics &) noexcept -> bool = default;
};

/// Feature-only analysis result. No reference audio is retained: the struct is
/// the complete output of the analyzers (SELF-SYNTH §4, privacy rule).
struct AnalysisFeatures {
    bool valid{false};
    std::uint64_t frames{0};
    KeyEstimate key{};
    ChordEstimate chord{};
    TempoEstimate tempo{};
    SpectralBalance spectral{};
    Dynamics dynamics{};
    StereoImage stereo{};
    EffectSignature effects{};
    HarmonicStatistics harmony{};
    ChromaVector chroma{};

    friend auto operator==(const AnalysisFeatures &,
                           const AnalysisFeatures &) noexcept -> bool = default;
};

/// Normalised feature vector used for profile aggregation and similarity.
[[nodiscard]] auto
to_vector(const AnalysisFeatures &features) -> std::array<double, feature_dimensions>;

/// Clamps to 0..1, leaving NaN as 0 so a malformed analyzer cannot poison a
/// profile.
[[nodiscard]] auto unit(double value) noexcept -> double;

} // namespace selfsynth::analysis
