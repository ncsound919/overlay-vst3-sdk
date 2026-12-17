#include "selfsynth/session/runner.hpp"

#include "selfsynth/common/rng.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace selfsynth::session {
namespace {

constexpr double timing_epsilon = 1.0e-9;

/// Independent salt: a key lift must not consume the same random values as the
/// progression it transposes, or the harmony would change twice per lift.
constexpr std::uint64_t lift_salt = 0x4B45594C4946544BULL;

[[nodiscard]] auto derive_seed(std::uint64_t seed, int ordinal) noexcept -> std::uint64_t {
    common::Rng rng{seed ^ (0x9E3779B97F4A7C15ULL *
                            static_cast<std::uint64_t>(static_cast<std::uint32_t>(ordinal)))};
    return rng.next();
}

/// The key one progression is generated in. A pure function of the session
/// seed, ordinal and taste, so lookahead, restore and set_taste all agree.
[[nodiscard]] auto phrase_key(const SessionConfig &config, int ordinal) -> music::Key {
    const auto amount = std::clamp(config.taste.key_lift, 0.0, 1.0);
    if (!(amount > 0.0) || config.progressions_per_phrase <= 0) {
        return config.key;
    }

    const auto phrase = ordinal / config.progressions_per_phrase;
    if (phrase <= 0) {
        return config.key;
    }

    common::Rng rng{config.seed ^ lift_salt ^
                    (0x9E3779B97F4A7C15ULL * static_cast<std::uint64_t>(phrase))};
    const auto draw = rng.unit();
    if (draw >= amount) {
        return config.key;
    }

    // Inside the lift band [0, amount), split evenly between a whole tone and a
    // major third.
    const auto upper = draw / amount;
    const auto semitones = upper < 0.5 ? 2 : 4;
    return music::Key{music::transpose_pitch_class(config.key.tonic(), semitones),
                      config.key.mode()};
}

} // namespace

SessionRunner::SessionRunner(SessionConfig config, const generator::Generator &generator,
                             EventSink sink)
    : config_(std::move(config)), generator_(generator), sink_(std::move(sink)) {
    const auto tempo = std::clamp(config_.tempo_bpm, 20.0, 300.0);
    const auto beats = std::clamp(config_.beats_per_bar, 1, 16);
    bar_seconds_ = 60.0 / tempo * static_cast<double>(beats);
    config_.lookahead = std::clamp(config_.lookahead, 1, 8);
    config_.progressions_per_phrase = std::clamp(config_.progressions_per_phrase, 1, 64);
    config_.taste = taste::sanitise(config_.taste);
}

void SessionRunner::emit(SessionEventKind kind, int ordinal, taste::Button button) {
    if (!sink_) {
        return;
    }
    sink_(SessionEvent{kind, bar_, ordinal, button});
}

void SessionRunner::prepare_lookahead() {
    const auto target = static_cast<std::size_t>(config_.lookahead);
    while (upcoming_.size() < target) {
        const auto ordinal = next_ordinal_++;
        generator::GenerateRequest request;
        request.seed = derive_seed(config_.seed, ordinal);
        request.key = phrase_key(config_, ordinal);
        request.taste = config_.taste;

        const auto result = generator_.generate(request);
        progressions_.push_back(
            log::StoredProgression{ordinal, result.progression, request.seed, false, false});
        upcoming_.push_back(ordinal);
        emit(SessionEventKind::prepared, ordinal);
    }
}

void SessionRunner::start() {
    progressions_.clear();
    feedback_.clear();
    upcoming_.clear();
    current_ordinal_ = -1;
    next_ordinal_ = 0;
    bar_ = 0;
    bar_in_progression_ = 0;
    elapsed_ = 0.0;
    pending_next_ = false;
    state_ = RunnerState::running;

    prepare_lookahead();
    if (!upcoming_.empty()) {
        current_ordinal_ = upcoming_.front();
        upcoming_.pop_front();
        emit(SessionEventKind::handoff, current_ordinal_);
    }
    prepare_lookahead();
}

auto SessionRunner::restore(const log::SessionRecord &record, int current_ordinal) -> bool {
    if (record.progressions.empty()) {
        return false;
    }

    // Validate against the record before touching any state, so a failed restore
    // leaves the live session exactly as it was.
    int highest = -1;
    const log::StoredProgression *target = nullptr;
    for (const auto &stored : record.progressions) {
        highest = std::max(highest, stored.ordinal);
        if (stored.ordinal == current_ordinal) {
            target = &stored;
        }
    }
    if (current_ordinal < 0) {
        for (const auto &stored : record.progressions) {
            if (stored.ordinal == highest) {
                target = &stored;
            }
        }
    }
    if (target == nullptr) {
        return false;
    }

    if (!record.id.empty()) {
        config_.id = record.id;
    }
    config_.seed = record.seed;
    config_.key = record.key;
    config_.taste = taste::sanitise(record.taste);

    progressions_ = record.progressions;
    feedback_ = record.feedback;
    upcoming_.clear();

    bar_ = 0;
    bar_in_progression_ = 0;
    elapsed_ = 0.0;
    pending_next_ = false;
    current_ordinal_ = target->ordinal;
    next_ordinal_ = highest + 1;
    state_ = RunnerState::running;

    emit(SessionEventKind::handoff, current_ordinal_);
    prepare_lookahead();
    return true;
}

void SessionRunner::set_taste(const taste::TasteBias &taste) {
    config_.taste = taste::sanitise(taste);

    // Lookahead that has not started playing was generated with the old taste.
    // Drop it so the next handoffs reflect the new one; the current slot and
    // everything already played stay exactly as they were.
    progressions_.erase(std::remove_if(progressions_.begin(), progressions_.end(),
                                       [this](const log::StoredProgression &stored) {
                                           return stored.ordinal > current_ordinal_;
                                       }),
                        progressions_.end());
    upcoming_.clear();
    next_ordinal_ = current_ordinal_ + 1;
    if (state_ == RunnerState::running) {
        prepare_lookahead();
    }
}

void SessionRunner::pause() {
    if (state_ == RunnerState::running) {
        state_ = RunnerState::paused;
    }
}

void SessionRunner::resume() {
    if (state_ == RunnerState::paused) {
        state_ = RunnerState::running;
    }
}

void SessionRunner::stop() {
    if (state_ != RunnerState::idle) {
        state_ = RunnerState::stopped;
    }
}

auto SessionRunner::current_mutable() noexcept -> log::StoredProgression * {
    // Ordinals are identities, not indices: a restored session may have gaps.
    for (auto &stored : progressions_) {
        if (stored.ordinal == current_ordinal_) {
            return &stored;
        }
    }
    return nullptr;
}

auto SessionRunner::current() const noexcept -> const log::StoredProgression * {
    for (const auto &stored : progressions_) {
        if (stored.ordinal == current_ordinal_) {
            return &stored;
        }
    }
    return nullptr;
}

void SessionRunner::handoff() {
    // The lookahead pool is filled before playback, so this never generates on
    // the boundary path in steady state.
    if (upcoming_.empty()) {
        prepare_lookahead();
    }
    if (upcoming_.empty()) {
        return;
    }

    current_ordinal_ = upcoming_.front();
    upcoming_.pop_front();
    bar_in_progression_ = 0;
    pending_next_ = false;
    emit(SessionEventKind::handoff, current_ordinal_);
    prepare_lookahead();
}

void SessionRunner::on_bar_boundary() {
    ++bar_;
    ++bar_in_progression_;

    const auto *slot = current();
    const auto length = slot != nullptr ? slot->progression.bars() : 1;
    if (pending_next_ || bar_in_progression_ >= length) {
        handoff();
    }
}

auto SessionRunner::advance(double seconds) -> int {
    if (state_ != RunnerState::running || !(seconds > 0.0)) {
        return 0;
    }

    elapsed_ += seconds;
    int boundaries = 0;
    while (elapsed_ + timing_epsilon >= bar_seconds_) {
        elapsed_ -= bar_seconds_;
        if (elapsed_ < 0.0) {
            elapsed_ = 0.0;
        }
        on_bar_boundary();
        ++boundaries;
    }
    return boundaries;
}

auto SessionRunner::request_next() -> bool {
    if (state_ != RunnerState::running) {
        return false;
    }
    pending_next_ = true;
    emit(SessionEventKind::next_requested, current_ordinal_);
    return true;
}

auto SessionRunner::replace_current(const music::Progression &progression) -> bool {
    auto *slot = current_mutable();
    if (slot == nullptr || state_ == RunnerState::stopped) {
        return false;
    }
    slot->progression = progression;
    emit(SessionEventKind::handoff, slot->ordinal);
    return true;
}

auto SessionRunner::keep() -> bool {
    auto *slot = current_mutable();
    if (state_ != RunnerState::running || slot == nullptr) {
        return false;
    }
    if (slot->kept) {
        return false;
    }

    slot->kept = true;
    feedback_.push_back(taste::FeedbackEvent{bar_, taste::Button::keep});
    emit(SessionEventKind::kept, slot->ordinal, taste::Button::keep);
    return true;
}

auto SessionRunner::feedback(taste::Button button) -> bool {
    if (button == taste::Button::keep) {
        return keep();
    }
    if (state_ != RunnerState::running || current() == nullptr) {
        return false;
    }

    feedback_.push_back(taste::FeedbackEvent{bar_, button});
    emit(SessionEventKind::feedback, current_ordinal_, button);
    return true;
}

auto SessionRunner::to_record() const -> log::SessionRecord {
    log::SessionRecord record;
    record.id = config_.id;
    record.seed = config_.seed;
    record.key = config_.key;
    record.preset = generator_.preset();
    record.taste = config_.taste;
    record.progressions = progressions_;
    record.feedback = feedback_;
    return record;
}

} // namespace selfsynth::session
