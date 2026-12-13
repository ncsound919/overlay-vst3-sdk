#pragma once

#include <algorithm>
#include <cmath>

namespace synth_foundation {

// Linear/analog-style ADSR envelope. RT-safe, no allocation.
// Times are in seconds; sustain is 0..1.
class AdsrEnvelope {
public:
    enum class Stage : unsigned char { Idle, Attack, Decay, Sustain, Release };

    void setSampleRate(double sampleRate) noexcept {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
        recalc();
    }

    void setAttack(float seconds) noexcept { attack_ = std::max(0.0f, seconds); recalc(); }
    void setDecay(float seconds) noexcept { decay_ = std::max(0.0f, seconds); recalc(); }
    void setSustain(float level) noexcept { sustain_ = std::clamp(level, 0.0f, 1.0f); }
    void setRelease(float seconds) noexcept { release_ = std::max(0.0f, seconds); recalc(); }

    void setParameters(float attackSeconds, float decaySeconds, float sustainLevel, float releaseSeconds) noexcept {
        attack_ = std::max(0.0f, attackSeconds);
        decay_ = std::max(0.0f, decaySeconds);
        sustain_ = std::clamp(sustainLevel, 0.0f, 1.0f);
        release_ = std::max(0.0f, releaseSeconds);
        recalc();
    }

    void noteOn() noexcept {
        stage_ = Stage::Attack;
        if (attackRate_ <= 0.0f) {
            level_ = 1.0f;
            stage_ = decayRate_ > 0.0f ? Stage::Decay : Stage::Sustain;
        }
    }

    void noteOff() noexcept {
        if (stage_ == Stage::Idle) return;
        stage_ = Stage::Release;
        if (releaseRate_ <= 0.0f) {
            level_ = 0.0f;
            stage_ = Stage::Idle;
        }
    }

    void reset() noexcept {
        stage_ = Stage::Idle;
        level_ = 0.0f;
    }

    // Force to sustain/idle without retrigger envelope (useful for legato).
    void setLevel(float level) noexcept { level_ = std::clamp(level, 0.0f, 1.0f); }

    float next() noexcept {
        switch (stage_) {
            case Stage::Idle:
                level_ = 0.0f;
                break;
            case Stage::Attack:
                if (attackRate_ <= 0.0f) {
                    level_ = 1.0f;
                    stage_ = Stage::Decay;
                } else {
                    level_ += attackRate_;
                    if (level_ >= 1.0f) {
                        level_ = 1.0f;
                        stage_ = decayRate_ > 0.0f ? Stage::Decay : Stage::Sustain;
                    }
                }
                break;
            case Stage::Decay:
                if (decayRate_ <= 0.0f) {
                    level_ = sustain_;
                    stage_ = Stage::Sustain;
                } else {
                    level_ -= decayRate_ * (level_ - sustain_ + 1e-6f);
                    // Linear-ish fallback toward sustain; keep stable and simple.
                    level_ += (sustain_ - level_) * decayCoeff_;
                    if (std::abs(level_ - sustain_) < 1e-5f || level_ < sustain_) {
                        level_ = sustain_;
                        stage_ = Stage::Sustain;
                    }
                }
                break;
            case Stage::Sustain:
                level_ = sustain_;
                break;
            case Stage::Release:
                if (releaseRate_ <= 0.0f) {
                    level_ = 0.0f;
                    stage_ = Stage::Idle;
                } else {
                    level_ += (0.0f - level_) * releaseCoeff_;
                    if (level_ <= 1e-5f) {
                        level_ = 0.0f;
                        stage_ = Stage::Idle;
                    }
                }
                break;
        }
        return level_;
    }

    float getLevel() const noexcept { return level_; }
    Stage getStage() const noexcept { return stage_; }
    bool isActive() const noexcept { return stage_ != Stage::Idle; }

private:
    static float coeffForTime(float seconds, double sampleRate) noexcept {
        if (seconds <= 0.0f) return 0.0f;
        const double samples = sampleRate * static_cast<double>(seconds);
        if (samples <= 0.0) return 0.0f;
        return static_cast<float>(1.0 - std::exp(-1.0 / samples));
    }

    void recalc() noexcept {
        attackRate_ = attack_ <= 0.0f ? 0.0f : 1.0f / static_cast<float>(sampleRate_ * attack_);
        decayCoeff_ = coeffForTime(decay_, sampleRate_);
        releaseCoeff_ = coeffForTime(release_, sampleRate_);
        decayRate_ = decay_ <= 0.0f ? 0.0f : 1.0f;
        releaseRate_ = release_ <= 0.0f ? 0.0f : 1.0f;
    }

    double sampleRate_ = 44100.0;
    float attack_ = 0.01f;
    float decay_ = 0.1f;
    float sustain_ = 0.8f;
    float release_ = 0.2f;

    float attackRate_ = 0.0f;
    float decayRate_ = 0.0f;
    float releaseRate_ = 0.0f;
    float decayCoeff_ = 0.0f;
    float releaseCoeff_ = 0.0f;

    float level_ = 0.0f;
    Stage stage_ = Stage::Idle;
};

} // namespace synth_foundation
