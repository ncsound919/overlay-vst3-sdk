#pragma once

#include <array>
#include <cstdint>
#include <algorithm>

namespace synth_foundation {

enum class StealMode : uint8_t { Oldest = 0, LowestNote, HighestNote };

template <size_t MaxVoices = 16>
class VoiceAllocator {
public:
    struct VoiceSlot {
        int note = -1;
        int velocity = 0;
        uint32_t age = 0;
        bool active = false;
    };

    void reset() noexcept {
        for (auto& v : voices_) v = VoiceSlot {};
        nextAge_ = 1;
        activeCount_ = 0;
    }

    void setVoiceCount(size_t count) noexcept {
        voiceCount_ = std::clamp(count, size_t{1}, MaxVoices);
        // Deactivate voices above the limit.
        for (size_t i = voiceCount_; i < MaxVoices; ++i) {
            if (voices_[i].active) { voices_[i].active = false; voices_[i].note = -1; }
        }
        recomputeActiveCount();
    }

    size_t getVoiceCount() const noexcept { return voiceCount_; }

    // Returns voice index assigned, or -1 if none (shouldn't happen with stealing).
    int noteOn(int note, int velocity) noexcept {
        note = std::clamp(note, 0, 127);
        velocity = std::clamp(velocity, 0, 127);

        // Reuse existing voice playing same note if present.
        for (size_t i = 0; i < voiceCount_; ++i) {
            if (voices_[i].active && voices_[i].note == note) {
                voices_[i].velocity = velocity;
                voices_[i].age = nextAge_++;
                return static_cast<int>(i);
            }
        }

        // Find free voice.
        for (size_t i = 0; i < voiceCount_; ++i) {
            if (!voices_[i].active) {
                assign(i, note, velocity);
                return static_cast<int>(i);
            }
        }

        // Steal.
        const int victim = findStealVictim();
        if (victim >= 0) {
            assign(static_cast<size_t>(victim), note, velocity);
            return victim;
        }
        return -1;
    }

    // Returns voice index released, or -1 if note not found.
    int noteOff(int note) noexcept {
        note = std::clamp(note, 0, 127);
        for (size_t i = 0; i < voiceCount_; ++i) {
            if (voices_[i].active && voices_[i].note == note) {
                voices_[i].active = false;
                voices_[i].note = -1;
                recomputeActiveCount();
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void setStealMode(StealMode mode) noexcept { stealMode_ = mode; }
    StealMode getStealMode() const noexcept { return stealMode_; }

    const VoiceSlot& voice(size_t index) const noexcept { return voices_[index < MaxVoices ? index : 0]; }
    VoiceSlot& voice(size_t index) noexcept { return voices_[index < MaxVoices ? index : 0]; }

    size_t activeCount() const noexcept { return activeCount_; }

private:
    void assign(size_t i, int note, int velocity) noexcept {
        const bool wasActive = voices_[i].active;
        voices_[i].active = true;
        voices_[i].note = note;
        voices_[i].velocity = velocity;
        voices_[i].age = nextAge_++;
        if (!wasActive) ++activeCount_;
    }

    int findStealVictim() const noexcept {
        int victim = -1;
        for (size_t i = 0; i < voiceCount_; ++i) {
            if (!voices_[i].active) continue;
            if (victim < 0) { victim = static_cast<int>(i); continue; }
            const auto& v = voices_[i];
            const auto& best = voices_[static_cast<size_t>(victim)];
            switch (stealMode_) {
                case StealMode::Oldest:
                    if (v.age < best.age) victim = static_cast<int>(i);
                    break;
                case StealMode::LowestNote:
                    if (v.note < best.note) victim = static_cast<int>(i);
                    break;
                case StealMode::HighestNote:
                    if (v.note > best.note) victim = static_cast<int>(i);
                    break;
            }
        }
        return victim;
    }

    void recomputeActiveCount() noexcept {
        size_t n = 0;
        for (size_t i = 0; i < voiceCount_; ++i) if (voices_[i].active) ++n;
        activeCount_ = n;
    }

    std::array<VoiceSlot, MaxVoices> voices_ {};
    size_t voiceCount_ = MaxVoices;
    size_t activeCount_ = 0;
    uint32_t nextAge_ = 1;
    StealMode stealMode_ = StealMode::Oldest;
};

} // namespace synth_foundation
