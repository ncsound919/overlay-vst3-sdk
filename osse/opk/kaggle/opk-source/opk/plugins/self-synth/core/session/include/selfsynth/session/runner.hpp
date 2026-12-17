#pragma once

#include "selfsynth/generator/generator.hpp"
#include "selfsynth/log/records.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace selfsynth::session {

enum class RunnerState : std::uint8_t {
    idle = 0,
    running,
    paused,
    stopped,
};

struct SessionConfig {
    std::string id{"session"};
    /// Session seed; per-progression seeds are derived from it deterministically.
    std::uint64_t seed{1};
    music::Key key{music::PitchClass::c, music::Mode::major};
    taste::TasteBias taste{};
    double tempo_bpm{112.0};
    int beats_per_bar{4};
    /// Progressions per phrase. At each phrase boundary a key lift is decided
    /// from `taste.key_lift`: the phrase plays up a whole tone (or a major
    /// third) while every progression remains in its own key. 0 disables the
    /// probability, 1 lifts every phrase after the first.
    int progressions_per_phrase{4};
    /// Progressions generated ahead of playback, so a bar-boundary handoff never
    /// waits on generation.
    int lookahead{2};
};

enum class SessionEventKind : std::uint8_t {
    prepared = 0,
    handoff,
    kept,
    feedback,
    next_requested,
};

struct SessionEvent {
    SessionEventKind kind{SessionEventKind::prepared};
    int bar{0};
    int ordinal{-1};
    taste::Button button{taste::Button::mix};

    friend auto operator==(const SessionEvent &, const SessionEvent &) noexcept -> bool = default;
};

/// Autonomous session state machine: virtual clock, lookahead generation,
/// bar-boundary handoff, Next and Keep. Generation happens off the audio thread;
/// callers publish the current slot at the handoff.
class SessionRunner {
  public:
    using EventSink = std::function<void(const SessionEvent &)>;

    SessionRunner(SessionConfig config, const generator::Generator &generator, EventSink sink = {});

    void start();
    void pause();
    void resume();
    void stop();

    /// Advances the virtual clock by `seconds`. Returns the number of bar
    /// boundaries crossed; one event per boundary is emitted through the sink.
    auto advance(double seconds) -> int;

    /// Skips to the next progression at the next bar boundary.
    [[nodiscard]] auto request_next() -> bool;
    /// Replaces the current progression's harmony in place (per-bar editing).
    /// Ordinal, seed and flags are preserved, so the log still reproduces the
    /// edit; the sink receives a handoff so the audio side republishes it.
    [[nodiscard]] auto replace_current(const music::Progression &progression) -> bool;
    /// Marks the current progression as kept and records a Keep feedback event.
    [[nodiscard]] auto keep() -> bool;
    [[nodiscard]] auto feedback(taste::Button button) -> bool;

    [[nodiscard]] auto state() const noexcept -> RunnerState { return state_; }
    [[nodiscard]] auto bar() const noexcept -> int { return bar_; }
    [[nodiscard]] auto bar_seconds() const noexcept -> double { return bar_seconds_; }
    [[nodiscard]] auto current() const noexcept -> const log::StoredProgression *;
    [[nodiscard]] auto prepared_count() const noexcept -> std::size_t { return upcoming_.size(); }
    [[nodiscard]] auto config() const noexcept -> const SessionConfig & { return config_; }
    [[nodiscard]] auto
    progressions() const noexcept -> const std::vector<log::StoredProgression> & {
        return progressions_;
    }

    /// Snapshot for persistence: full session state, not just what has played.
    [[nodiscard]] auto to_record() const -> log::SessionRecord;

    /// Restores a saved session from its record. Saved progressions keep their
    /// ordinals (they are the identity the log is keyed by); the current slot
    /// becomes `current_ordinal`, or the highest saved ordinal when negative.
    /// The lookahead pool is regenerated after the highest saved ordinal, so
    /// generation continues deterministically from the saved seed. The caller
    /// must configure the generator's preset to match the record before calling.
    /// Returns false (leaving the runner untouched) when the record is empty or
    /// `current_ordinal` does not name a saved progression.
    [[nodiscard]] auto restore(const log::SessionRecord &record, int current_ordinal = -1) -> bool;

    /// Changes the taste used for future generation without disturbing the
    /// current progression or the saved history. Unplayed lookahead generated
    /// with the old taste is replaced; already-played slots are untouched.
    /// The bias is sanitised first, so a hostile caller cannot poison the
    /// generator with NaN or out-of-range values.
    void set_taste(const taste::TasteBias &taste);

  private:
    void prepare_lookahead();
    void emit(SessionEventKind kind, int ordinal, taste::Button button = taste::Button::mix);
    void handoff();
    void on_bar_boundary();
    [[nodiscard]] auto current_mutable() noexcept -> log::StoredProgression *;

    SessionConfig config_;
    const generator::Generator &generator_;
    EventSink sink_;

    RunnerState state_{RunnerState::idle};
    double bar_seconds_{2.0};
    double elapsed_{0.0};

    int bar_{0};
    int bar_in_progression_{0};
    bool pending_next_{false};

    int next_ordinal_{0};
    int current_ordinal_{-1};
    std::deque<int> upcoming_;
    std::vector<log::StoredProgression> progressions_;
    std::vector<taste::FeedbackEvent> feedback_;
};

} // namespace selfsynth::session
