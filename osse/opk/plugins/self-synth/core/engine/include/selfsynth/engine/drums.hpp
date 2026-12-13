#pragma once

#include "selfsynth/common/rng.hpp"
#include "selfsynth/engine/drumkit.hpp"
#include "selfsynth/engine/filter.hpp"
#include "selfsynth/engine/types.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <vector>

namespace selfsynth::engine {

enum class DrumType : std::uint8_t {
    kick = 0,
    snare,
    hat,
    clap,
};

/// Kit-wide voicing. Replacing the drum sound means choosing one of these, not
/// loading samples.
struct DrumCharacter {
    double tuning{1.0};
    double decay_scale{1.0};
    double noise_cutoff{6000.0};
    double drive{1.0};

    friend auto operator==(const DrumCharacter &, const DrumCharacter &) noexcept -> bool = default;
};

/// Small machine-style kit synthesised from primitives. No samples are loaded
/// or shipped. Each kit voice owns its noise filter and pan, so triggering a hat
/// can never colour a snare.
class DrumKit {
  public:
    void prepare(double sample_rate, std::uint64_t seed = 0) noexcept;
    void reset() noexcept;

    void set_character(const DrumCharacter &character) noexcept;
    [[nodiscard]] auto character() const noexcept -> const DrumCharacter & { return character_; }

    /// Loads a whole kit of one-shots. This is how the drum part changes kit: the
    /// four voices come from one table, so a half-loaded kit cannot exist.
    void load_kit(const DrumKitSpec &kit) noexcept;
    [[nodiscard]] auto kit_id() const noexcept -> std::string_view { return kit_id_; }

    /// Replaces one drum with a decoded one-shot. Written from the message
    /// thread into the inactive buffer, then published with a release store, so
    /// the audio thread never sees a half-written sample.
    void load_user_sample(DrumType drum, std::span<const float> samples,
                          double source_rate) noexcept;
    [[nodiscard]] auto user_sample_frames(DrumType drum) const noexcept -> int;

    /// 1.5 s at 48 kHz: long enough for a crash or a full clap tail, small
    /// enough that four stereo-buffered slots stay a few megabytes.
    static constexpr int max_user_sample_frames = 72000;

    void trigger(DrumType drum, float velocity = 1.0F) noexcept;
    void render(Sample *left, Sample *right, int frames) noexcept;

  private:
    static constexpr int voice_count = 8;

    struct Voice {
        DrumType type{DrumType::kick};
        bool active{false};
        bool fresh{true};
        float velocity{1.0F};
        double phase{0.0};
        double frequency{120.0};
        double decay{0.999};
        int age{0};
        double pan{0.0};
        double noise_mix{0.5};
        double drive{1.0};
        int user_slot{-1};
        int user_length{0};
        int user_pos{0};
        StateVariableFilter noise_filter;
    };

    [[nodiscard]] auto render_voice(Voice &voice) noexcept -> Sample;

    double sample_rate_{default_sample_rate};
    std::array<Voice, voice_count> voices_{};
    int next_voice_{0};
    common::Rng rng_{0};
    DrumCharacter character_{};
    std::array<DrumOneShot, 4> shots_{};
    std::string_view kit_id_{};

    /// Heap storage, allocated only when a slot is actually loaded. Keeping
    /// four 1.5 s buffers inline made `Engine` megabytes wide, which is a
    /// problem for any caller that constructs one on the stack (tests do).
    struct UserSample {
        std::vector<Sample> samples{};
        int length{0};
    };
    std::array<std::array<UserSample, 2>, 4> user_{};
    std::array<std::atomic<int>, 4> user_slot_{};
};

} // namespace selfsynth::engine
