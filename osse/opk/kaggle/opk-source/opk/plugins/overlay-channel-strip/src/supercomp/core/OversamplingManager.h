#pragma once

#include "../dynamics/CompressorTypes.h"
#include <array>
#include <vector>

namespace supercomp::dsp {

// JUCE-agnostic oversampling manager for nonlinear DSP stages.
// Foundation: cascaded 2x halfband FIR stages (2x = 1 stage, 4x = 2 stages).
// RT-safe in process methods: no allocation/locks/IO. prepare() allocates buffers.
class OversamplingManager {
public:
    static constexpr int kMaxChannels = 2;

    void prepare(const ProcessSpec& spec, OversamplingMode mode);
    void reset() noexcept;
    void setMode(OversamplingMode mode);

    [[nodiscard]] OversamplingMode mode() const noexcept { return mode_; }
    [[nodiscard]] int factor() const noexcept;
    [[nodiscard]] int latencySamples() const noexcept { return latencySamples_; }

    // Round-trip latency (upsample + downsample filters) in base-rate samples.
    // A 17-tap halfband FIR has group delay 8 at its stage rate, and the delay is
    // incurred once on the way up and once on the way down.
    [[nodiscard]] static constexpr int latencySamplesFor(OversamplingMode mode) noexcept {
        switch (mode) {
            case OversamplingMode::X2: return 8;  // 8 @ 2x up + 8 @ 2x down
            case OversamplingMode::X4: return 12; // (8@2x + 8@4x) up + (8@2x + 8@4x) down
            case OversamplingMode::None:
            default: return 0;
        }
    }

    // Upper bound across modes; use to size delay lines that must cover any OS setting.
    static constexpr int kMaxLatencySamples = 12;

    // Upsample one channel. Returns pointer to internal upsampled buffer and sets outNum = numSamples*factor.
    float* upsample(int channel, const float* input, int numSamples, int& outNum) noexcept;
    // Downsample upsampled data into output. numUpSamples must equal numSamples*factor.
    void downsample(int channel, const float* upInput, int numUpSamples, float* output) noexcept;

    [[nodiscard]] float* upBuffer(int channel) noexcept;
    [[nodiscard]] int upBufferSize() const noexcept { return upBufferSize_; }

private:
    struct Stage {
        static constexpr int kTaps = 17; // delay 8 @ stage rate => integer base latency: 2x=4, 4x=6
        std::array<float, kTaps> coeff{};
        std::array<float, kTaps> zUp{};
        std::array<float, kTaps> zDown{};
    };

    void configure();
    static float applyFir(Stage& s, float x, std::array<float, Stage::kTaps>& z) noexcept;

    ProcessSpec spec_{};
    OversamplingMode mode_ = OversamplingMode::None;
    int latencySamples_ = 0;
    int upBufferSize_ = 0;
    // stages_[channel][stageIndex]
    std::array<std::array<Stage, 2>, kMaxChannels> stages_{};
    std::array<std::vector<float>, kMaxChannels> up2_{};
    std::array<std::vector<float>, kMaxChannels> up4_{};
};

} // namespace supercomp::dsp
