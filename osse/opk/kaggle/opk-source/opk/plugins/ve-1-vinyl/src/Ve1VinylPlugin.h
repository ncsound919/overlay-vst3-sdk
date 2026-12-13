#pragma once

// VE-1 Vinyl port: wraps the JUCE-free vinyl-engine primitives from
// VE-1/vinyl-engine in an OPK plugin.
//
// Signal path (matching VE-1's first integration slice):
//   input -> wow/flutter variable delay -> groove HF loss -> crackle +
//   surface noise + mains hum -> phono coloration shelves -> saturation ->
//   wet/dry -> output trim -> safety limiter

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <span>

#include <opk/plugin.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <vinyl/core/RandomStreams.h>
#include <vinyl/dsp/SmoothedValue.h>
#include <vinyl/noise/CrackleSource.h>
#include <vinyl/rt/ScopedNoDenormals.h>
#include <vinyl/tracing/TracingSolver.h>
#include <vinyl/transport/PlaybackPhase.h>

#include "opk_params.generated.h"

namespace opk::plugins {

class Ve1VinylPlugin final : public Plugin {
  public:
    enum Param : int {
        kRecordCondition = 0,
        kPhonoColour,
        kWowFlutter,
        kCrackle,
        kSurfaceNoise,
        kHum,
        kDrive,
        kMix,
        kGain,
        kTipRadius,
        kTracing,
        kNumParams,
    };

    Ve1VinylPlugin() noexcept {
        static_assert(opk::generated::kVe1VinylParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerVe1VinylParams(params_);
        opk::generated::registerVe1VinylMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName, opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId, false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        // Outer-groove surface speed at 33 1/3 rpm, 128.5 mm radius.
        const double grooveSpeed = vinyl::transport::kTwoPi * 0.1285 * (100.0 / 3.0) / 60.0;
        grooveDx_ = grooveSpeed / sampleRate_;
        for (auto& smoother : smoothed_)
            smoother.reset(sampleRate_, 0.02);
        reset();
    }

    void reset() override {
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setCurrentAndTarget(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }
        streams_ = vinyl::core::RandomStreams{kSeed};
        crackle_.prepare(sampleRate_, streams_.crackle);
        phase_.reset();
        delayL_.fill(0.0f);
        delayR_.fill(0.0f);
        delayWrite_ = 0;
        lpL_ = 0.0f;
        lpR_ = 0.0f;
        flutterPhase_ = 0.0;
        humPhase_ = 0.0;
        shelfLow_.reset();
        shelfHigh_.reset();
        lastPhono_ = -1.0f;
        limGain_ = 1.0f;
        wallYL_.fill(0.0);
        wallYR_.fill(0.0);
        xPosition_ = 0.0;
        lastTipRadius_ = -1.0f;
        for (int i = 0; i < meters_.size(); ++i)
            meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const vinyl::rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        const double sampleRate = context.sampleRate > 0.0 ? context.sampleRate : sampleRate_;
        if (!(sampleRate > 0.0)) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        const int channels = std::min(audio.numChannels, 2);
        float peakL = 0.0f;
        float peakR = 0.0f;

        for (int i = 0; i < audio.numFrames; ++i) {
            if ((i & 15) == 0) updateControl(sampleRate);

            // Turntable rotation: one wow cycle per revolution (33 1/3 rpm).
            phase_.advance(vinyl::transport::kTwoPi * (100.0 / 3.0) / 60.0, sampleRate);
            flutterPhase_ += vinyl::transport::kTwoPi * 6.3 / sampleRate;
            humPhase_ += vinyl::transport::kTwoPi * 50.0 / sampleRate;
            if (flutterPhase_ >= vinyl::transport::kTwoPi)
                flutterPhase_ -= vinyl::transport::kTwoPi;
            if (humPhase_ >= vinyl::transport::kTwoPi) humPhase_ -= vinyl::transport::kTwoPi;

            const float inL = audio.channels[0][i];
            const float inR = channels > 1 ? audio.channels[1][i] : inL;

            delayL_[static_cast<std::size_t>(delayWrite_)] = inL;
            delayR_[static_cast<std::size_t>(delayWrite_)] = inR;

            const float wow = static_cast<float>(std::sin(phase_.radians));
            const float flutter = static_cast<float>(std::sin(flutterPhase_));
            const float delaySamples = kBaseDelay + wowDepth_ * (wow + 0.35f * flutter);
            float wetL = readDelay(delayL_, delaySamples);
            float wetR = readDelay(delayR_, delaySamples);
            delayWrite_ = (delayWrite_ + 1) & (kDelaySize - 1);

            // Groove HF loss: worn records lose high frequencies.
            lpL_ += hfCoeff_ * (wetL - lpL_);
            lpR_ += hfCoeff_ * (wetR - lpR_);
            wetL = lpL_;
            wetR = lpR_;

            // Stylus tracing: the groove wall is the HF-limited signal. The
            // solver returns where the stylus centre actually rides, so the
            // result carries the tracing distortion a cartridge would read.
            std::move(wallYL_.begin() + 1, wallYL_.end(), wallYL_.begin());
            std::move(wallYR_.begin() + 1, wallYR_.end(), wallYR_.begin());
            wallYL_.back() = static_cast<double>(wetL) * kWallScale;
            wallYR_.back() = static_cast<double>(wetR) * kWallScale;
            xPosition_ += grooveDx_;
            if (tracingMix_ > 0.0f) {
                wetL += (traceWall(wallYL_, solverL_, wetL) - wetL) * tracingMix_;
                wetR += (traceWall(wallYR_, solverR_, wetR) - wetR) * tracingMix_;
            }

            // Stochastic surface: Poisson crackle events + continuous noise.
            const float crackle = static_cast<float>(crackle_.next());
            const float surface = static_cast<float>(
                (streams_.mechanicalNoise.uniform01() * 2.0 - 1.0) * surfaceGain_);
            const float hum = static_cast<float>(std::sin(humPhase_)) * humGain_ +
                              static_cast<float>(std::sin(humPhase_ * 3.0)) * humGain_ * 0.25f;
            wetL += crackle + surface + hum;
            wetR += crackle + surface * 0.93f + hum;

            // Phono coloration: low-shelf lift + HF rolloff.
            wetL = shelfHigh_.process(shelfLow_.process(wetL));
            wetR = shelfHigh_.process(shelfLow_.process(wetR));

            // Analogue headroom.
            wetL = saturate(wetL);
            wetR = saturate(wetR);

            float outL = inL + (wetL - inL) * mix_;
            float outR = inR + (wetR - inR) * mix_;
            outL *= gain_;
            outR *= gain_;

            // Safety limiter at -0.1 dBFS.
            const float peak = std::max(std::fabs(outL), std::fabs(outR));
            if (peak * limGain_ > kOutputCeiling) {
                limGain_ = kOutputCeiling / peak;
            } else {
                limGain_ = std::min(1.0f, limGain_ + 0.0005f);
            }
            outL *= limGain_;
            outR *= limGain_;

            audio.channels[0][i] = outL;
            if (channels > 1) audio.channels[1][i] = outR;

            peakL = std::max(peakL, std::fabs(outL));
            peakR = std::max(peakR, std::fabs(outR));
            scope_.write(outL, outR);
        }

        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index >= 0 && index < kNumParams) {
            targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
        }
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kMaxParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
            }
        }
        return true;
    }

  private:
    // RBJ biquad shelves for the phono coloration stage.
    struct Biquad {
        void reset() noexcept { z1_ = z2_ = 0.0; }

        void setLowShelf(double sampleRate, double frequency, double gainDb) noexcept {
            const Coefficients c = shelf(sampleRate, frequency, gainDb, true);
            b0_ = c.b0;
            b1_ = c.b1;
            b2_ = c.b2;
            a1_ = c.a1;
            a2_ = c.a2;
        }

        void setHighShelf(double sampleRate, double frequency, double gainDb) noexcept {
            const Coefficients c = shelf(sampleRate, frequency, gainDb, false);
            b0_ = c.b0;
            b1_ = c.b1;
            b2_ = c.b2;
            a1_ = c.a1;
            a2_ = c.a2;
        }

        float process(float input) noexcept {
            const double x = static_cast<double>(input);
            const double y = b0_ * x + z1_;
            z1_ = b1_ * x - a1_ * y + z2_;
            z2_ = b2_ * x - a2_ * y;
            return static_cast<float>(y);
        }

      private:
        struct Coefficients {
            double b0, b1, b2, a1, a2;
        };

        static Coefficients shelf(double sampleRate, double frequency, double gainDb,
                                  bool low) noexcept {
            constexpr double kPi = 3.14159265358979323846;
            const double A = std::pow(10.0, gainDb / 40.0);
            const double w0 = 2.0 * kPi * frequency / sampleRate;
            const double cosw = std::cos(w0);
            const double sinw = std::sin(w0);
            const double alpha = sinw * 0.5 * std::sqrt(2.0); // shelf slope S = 1
            const double beta = 2.0 * std::sqrt(A) * alpha;
            const double a0 =
                low ? (A + 1.0) + (A - 1.0) * cosw + beta : (A + 1.0) - (A - 1.0) * cosw + beta;
            Coefficients c{};
            if (low) {
                c.b0 = A * ((A + 1.0) - (A - 1.0) * cosw + beta) / a0;
                c.b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cosw) / a0;
                c.b2 = A * ((A + 1.0) - (A - 1.0) * cosw - beta) / a0;
                c.a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cosw) / a0;
                c.a2 = ((A + 1.0) + (A - 1.0) * cosw - beta) / a0;
            } else {
                c.b0 = A * ((A + 1.0) + (A - 1.0) * cosw + beta) / a0;
                c.b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cosw) / a0;
                c.b2 = A * ((A + 1.0) + (A - 1.0) * cosw - beta) / a0;
                c.a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cosw) / a0;
                c.a2 = ((A + 1.0) - (A - 1.0) * cosw - beta) / a0;
            }
            return c;
        }

        double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0, z1_ = 0.0, z2_ = 0.0;
    };

    static constexpr int kDelaySize = 256; // power of two
    static constexpr int kWallKnots = 64;
    static constexpr float kBaseDelay = 64.0f;
    static constexpr float kOutputCeiling = 0.989f;               // -0.1 dBFS
    static constexpr std::uint64_t kSeed = 0x56453156494E594Cull; // "VE1VINYL"

    void updateControl(double sampleRate) noexcept {
        for (int p = 0; p < kNumParams; ++p) {
            smoothed_[static_cast<std::size_t>(p)].setTarget(
                targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed));
        }

        const float condition = smoothed_[kRecordCondition].next() * 0.01f;
        const float phono = smoothed_[kPhonoColour].next() * 0.01f;
        const float wow = smoothed_[kWowFlutter].next() * 0.01f;
        const float crackle = smoothed_[kCrackle].next() * 0.01f;
        const float surfaceDb = smoothed_[kSurfaceNoise].next();
        const float humDb = smoothed_[kHum].next();
        const float drive = smoothed_[kDrive].next() * 0.01f;
        mix_ = smoothed_[kMix].next() * 0.01f;
        gain_ = std::pow(10.0f, smoothed_[kGain].next() * 0.05f);
        tipRadius_ = smoothed_[kTipRadius].next();
        tracingMix_ = smoothed_[kTracing].next() * 0.01f;

        wowDepth_ = wow * 24.0f;
        hfCoeff_ = 0.05f + 0.9f * (1.0f - condition);
        surfaceGain_ = std::pow(10.0f, surfaceDb * 0.05f);
        humGain_ = std::pow(10.0f, humDb * 0.05f);
        driveGain_ = 1.0f + drive * 9.0f;
        satNorm_ = 1.0f / std::tanh(driveGain_);

        // Solver geometry follows the tip radius. setConfig is a POD copy.
        if (tipRadius_ != lastTipRadius_) {
            vinyl::tracing::TracingConfig config;
            config.stylusRadius = static_cast<double>(tipRadius_) * 1e-6;
            config.mode = vinyl::tracing::TracingMode::Eco;
            config.maxNodes = 1024;
            config.maxSegments = 128;
            solverL_.setConfig(config);
            solverR_.setConfig(config);
            lastTipRadius_ = tipRadius_;
        }

        crackle_.setRate(1.0 + static_cast<double>(crackle) * 120.0);
        crackle_.setMeanAmplitude(0.02 + static_cast<double>(condition) * 0.25);
        crackle_.setMaxAmplitude(0.1 + static_cast<double>(condition) * 0.9);

        if (phono != lastPhono_) {
            shelfLow_.setLowShelf(sampleRate, 90.0, static_cast<double>(phono) * 6.0);
            shelfHigh_.setHighShelf(sampleRate, 8000.0, static_cast<double>(phono) * -14.0);
            lastPhono_ = phono;
        }
    }

    float saturate(float x) const noexcept { return std::tanh(x * driveGain_) * satNorm_; }

    // Solves the stylus envelope over the last kWallKnots wall samples. Returns
    // the stylus displacement in signal units, or the fallback when the solver
    // reports Failed (invalid geometry / window).
    float traceWall(const std::array<double, kWallKnots>& wall,
                    const vinyl::tracing::TracingSolver& solver, float fallback) noexcept {
        for (int i = 0; i < kWallKnots; ++i) {
            const int a = std::max(i - 1, 0);
            const int b = std::min(i + 1, kWallKnots - 1);
            wallSlopes_[static_cast<std::size_t>(i)] =
                (wall[static_cast<std::size_t>(b)] - wall[static_cast<std::size_t>(a)]) /
                (static_cast<double>(b - a) * grooveDx_);
        }

        vinyl::tracing::WallView view;
        view.y = wall.data();
        view.m = wallSlopes_.data();
        view.count = kWallKnots;
        view.dx = grooveDx_;
        view.x0 = xPosition_ - static_cast<double>(kWallKnots - 1) * grooveDx_;

        const double radius = static_cast<double>(tipRadius_) * 1e-6;
        const double xi = xPosition_ - (radius + 2.0 * grooveDx_);
        const vinyl::tracing::TracingResult result = solver.solve(view, xi);
        if (result.quality == vinyl::tracing::TracingQuality::Failed) return fallback;

        return std::clamp(static_cast<float>(result.stylusDisplacement / kWallScale), -4.0f, 4.0f);
    }

    float readDelay(const std::array<float, kDelaySize>& buffer,
                    float delaySamples) const noexcept {
        float readPos = static_cast<float>(delayWrite_) - delaySamples;
        while (readPos < 0.0f)
            readPos += static_cast<float>(kDelaySize);
        const int index0 = static_cast<int>(readPos) & (kDelaySize - 1);
        const int index1 = (index0 + 1) & (kDelaySize - 1);
        const float fraction = readPos - std::floor(readPos);
        return buffer[static_cast<std::size_t>(index0)] +
               (buffer[static_cast<std::size_t>(index1)] -
                buffer[static_cast<std::size_t>(index0)]) *
                   fraction;
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<vinyl::dsp::SmoothedValue<float>, kNumParams> smoothed_{};
    std::array<std::atomic<float>, kNumParams> targets_{};

    // vinyl-engine subsystems
    vinyl::core::RandomStreams streams_{kSeed};
    vinyl::noise::CrackleSource crackle_;
    vinyl::transport::PlaybackPhase phase_;

    std::array<float, kDelaySize> delayL_{};
    std::array<float, kDelaySize> delayR_{};
    int delayWrite_ = 0;

    Biquad shelfLow_;
    Biquad shelfHigh_;

    // Stylus tracing (vinyl::tracing::TracingSolver)
    static constexpr double kWallScale = 20e-6; // metres per signal unit
    std::array<double, kWallKnots> wallYL_{};
    std::array<double, kWallKnots> wallYR_{};
    std::array<double, kWallKnots> wallSlopes_{};
    vinyl::tracing::TracingSolver solverL_;
    vinyl::tracing::TracingSolver solverR_;
    double xPosition_ = 0.0;
    double grooveDx_ = 1e-5;
    float tipRadius_ = 7.5f;
    float tracingMix_ = 0.5f;
    float lastTipRadius_ = -1.0f;

    double sampleRate_ = kDefaultSampleRate;
    double flutterPhase_ = 0.0;
    double humPhase_ = 0.0;
    float wowDepth_ = 0.0f;
    float hfCoeff_ = 0.5f;
    float surfaceGain_ = 0.0f;
    float humGain_ = 0.0f;
    float driveGain_ = 1.0f;
    float satNorm_ = 1.0f;
    float mix_ = 1.0f;
    float gain_ = 1.0f;
    float lpL_ = 0.0f;
    float lpR_ = 0.0f;
    float limGain_ = 1.0f;
    float lastPhono_ = -1.0f;
};

} // namespace opk::plugins
