#pragma once

// Overlay Reverb on OPK: the IR-convolution reverb engine from the JUCE
// plugin, re-expressed against opk::Plugin.
//
//   input -> predelay -> convolution -> low/high cut -> tilt ->
//   modulated delay -> width -> output gain -> dry/wet -> output
//
// The convolution is zero-latency (direct head FIR + partitioned FFT tail),
// so the adapter has no latency to report and the dry/wet mix stays aligned.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>
#include <synth_foundation/SmoothedValue.h>

#include "dsp/Biquad.h"
#include "dsp/Convolution.h"
#include "dsp/IrLoader.h"
#include "dsp/NexusReverbEngine.h"
#include "opk_params.generated.h"

namespace opk::plugins {

namespace dsp = ::overlay::reverb::dsp;

// The convolution engine is published lock-free: the message thread builds a
// new engine and atomically exchanges it in; the audio thread loads the active
// pointer once per block and never locks. Retired engines are freed only after
// the audio epoch has advanced, so the audio thread can never touch a freed
// engine (see retired_ and collectRetired()).

class OverlayReverbPlugin final : public Plugin {
  public:
    enum Param : int {
        kIrLength = 0,
        kReverseIr,
        kNormalise,
        kQuality,
        kPredelay,
        kLowCut,
        kHighCut,
        kTilt,
        kWidth,
        kModRate,
        kModDepth,
        kMix,
        kOutput,
        // Nexus Reverb FDN fusion (append-only).
        kAlgorithm,
        kSpace,
        kSize,
        kDecay,
        kDamping,
        kDiffusion,
        kEarly,
        kStereo,
        kEqLow,
        kEqMid,
        kEqHigh,
        kFreeze,
        // Overlay Space extensions (character, modulation shape, IR shaping).
        kCharacter,
        kModShape,
        kIrAttack,
        kIrDecay,
        kIrBalance,
        kNumParams,
    };

    OverlayReverbPlugin() noexcept {
        static_assert(opk::generated::kOverlayReverbParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerOverlayReverbParams(params_);
        opk::generated::registerOverlayReverbMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
    }

    ~OverlayReverbPlugin() override {
        stopIrWorker();
        delete convActive_.exchange(nullptr, std::memory_order_acq_rel);
        for (auto& retired : retired_) delete retired.engine;
        retired_.clear();
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kReverbPluginName,
                                      opk::generated::kReverbPluginVendor,
                                      opk::generated::kReverbPluginVersion,
                                      opk::generated::kReverbPluginUniqueId,
                                      false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    // ------------------------------------------------------------------ IR --
    // Message thread. Returns false when the file is unreadable/unsupported.
    bool loadIrFile(const std::string& path) {
        {
            std::lock_guard lock(irMutex_);
            dsp::IrFile file = dsp::loadWav(path);
            if (!file.ok()) return false;

            irRawL_ = dsp::resample(file.left, file.sampleRate, sampleRate_);
            irRawR_ = dsp::resample(file.right, file.sampleRate, sampleRate_);
            irPath_ = path;
            irName_ = baseName(path);
            irSourceVersion_.fetch_add(1, std::memory_order_release);
        }
        rebuildIrSync();
        return true;
    }

    // Message thread. Feeds an in-memory IR (tests, host-side embedding).
    void loadIrSamples(const float* left, const float* right, int frames, double sampleRate) {
        if (frames <= 0) return;
        {
            std::lock_guard lock(irMutex_);
            std::vector<float> sourceL(left, left + frames);
            std::vector<float> sourceR(right != nullptr ? right : left,
                                       (right != nullptr ? right : left) + frames);
            irRawL_ = dsp::resample(sourceL, sampleRate, sampleRate_);
            irRawR_ = dsp::resample(sourceR, sampleRate, sampleRate_);
            irPath_.clear();
            irName_ = "In-memory IR";
            irSourceVersion_.fetch_add(1, std::memory_order_release);
        }
        rebuildIrSync();
    }

    bool hasIr() const noexcept { return !irRawL_.empty(); }
    const std::string& irPath() const noexcept { return irPath_; }

    // ------------------------------------------------------------ UI extras --
    std::string uiStateJson() override {
        std::lock_guard lock(irMutex_);

        std::string json = "{\"ir\":{\"name\":\"";
        json += jsonEscaped(irName_);
        json += "\",\"envelope\":[";
        char number[32];
        for (std::size_t i = 0; i < irEnvelope_.size(); ++i) {
            std::snprintf(number, sizeof(number), i == 0 ? "%.4f" : ",%.4f",
                          static_cast<double>(irEnvelope_[i]));
            json += number;
        }
        json += "]}}";
        return json;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "loadIr" && !payload.empty()) {
            (void) loadIrFile(std::string(payload));
            return uiStateJson();
        }
        return {};
    }

    // ------------------------------------------------------------ lifecycle --
    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = std::max(1, context.maxBlockSize);

        for (auto& smoother : smoothed_) smoother.setSampleRate(sampleRate_);
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setSmoothTimeMs(params_.info(i).smoothMs);
        }

        scratchL_.assign(static_cast<std::size_t>(maxBlockSize_), 0.0f);
        scratchR_.assign(static_cast<std::size_t>(maxBlockSize_), 0.0f);

        predelayL_.prepare(static_cast<int>(0.250 * sampleRate_) + 8);
        predelayR_.prepare(static_cast<int>(0.250 * sampleRate_) + 8);
        modL_.prepare(static_cast<int>(0.020 * sampleRate_) + 8);
        modR_.prepare(static_cast<int>(0.020 * sampleRate_) + 8);


        nexusEngine_.prepare(sampleRate_, maxBlockSize_);

        prepared_ = true;

        // Re-derive the IR at the new rate only when convolution is actually
        // in use: building it for every sample rate dominates prepare time
        // while the default algorithm is Nexus.
        {
            std::lock_guard lock(irMutex_);
            if (convolutionSelected() || !irPath_.empty()) {
                reloadIrSourceLocked();
            } else {
                irRawL_.clear();
                irRawR_.clear();
                irName_ = "Factory IR";
            }
        }
        if (convolutionSelected() || !irPath_.empty()) rebuildIrSync();
        startIrWorker();
        reset();
    }

    void reset() override {
        if (!prepared_) return;
        for (int i = 0; i < kNumParams; ++i) {
            smoothed_[static_cast<std::size_t>(i)].setImmediate(
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }

        predelayL_.reset();
        predelayR_.reset();
        nexusEngine_.reset();
        modL_.reset();
        modR_.reset();
        modPhase_ = 0.0;
        reverbIdle_ = false;
        modRandom_[0] = modRandom_[1] = 0.0f;
        modRandomTarget_[0] = modRandomTarget_[1] = 0.0f;
        modRandomCountdown_ = 0;
        charLpState_[0] = charLpState_[1] = 0.0f;

        lowCut_.reset();
        highCut_.reset();
        tiltLow_.reset();
        tiltHigh_.reset();

        {
            // The worker may be rebuilding: do not reset an engine it could
            // retire and free underneath us.
            std::lock_guard rebuild(rebuildMutex_);
            if (dsp::Convolution* engine = convActive_.load(std::memory_order_acquire)) {
                engine->reset();
            }
        }

        lastLowCut_ = -1.0f;
        lastHighCut_ = -1.0f;
        lastTilt_ = -2.0f;


        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    // -------------------------------------------------------------- process --
    OPK_NONBLOCKING void process(const ProcessContext&, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid() || !prepared_) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        // Marks this process call: a rebuild retired during it is not freed
        // until the epoch advances, i.e. until this call has finished.
        audioEpoch_.fetch_add(1, std::memory_order_acq_rel);
        dsp::Convolution* engine = convActive_.load(std::memory_order_acquire);

        const int channels = std::min(audio.numChannels, 2);
        if (channels <= 0 || audio.numFrames <= 0) return;

        // Algorithm 1 hands the block to the Nexus FDN engine; algorithm 0 is
        // the convolution path below.
        if (static_cast<int>(targets_[static_cast<std::size_t>(kAlgorithm)].load(
                std::memory_order_relaxed)) == 1) {
            processNexus(audio, channels);
            return;
        }

        const int capacity = static_cast<int>(scratchL_.size());
        float peakL = 0.0f;
        float peakR = 0.0f;

        for (int offset = 0; offset < audio.numFrames; offset += capacity) {
            const int n = std::min(audio.numFrames - offset, capacity);
            updateControl();

            for (int i = 0; i < n; ++i) {
                const float inL = audio.channels[0][offset + i];
                const float inR = channels > 1 ? audio.channels[1][offset + i] : inL;

                const float delay = predelayActive_ ? predelaySamples_ : 1.0f;
                const float dl = predelayL_.read(delay);
                const float dr = predelayR_.read(delay);
                predelayL_.write(inL);
                predelayR_.write(inR);

                scratchL_[static_cast<std::size_t>(i)] = predelayActive_ ? dl : inL;
                scratchR_[static_cast<std::size_t>(i)] = predelayActive_ ? dr : inR;
            }

            bool wetActive = false;
            if (engine && engine->hasIr()) {
                engine->process(scratchL_.data(), scratchR_.data(), n);
                wetActive = true;
            }

            for (int i = 0; i < n; ++i) {
                if (i != 0 && (i & 15) == 0) updateControl();

                const float inL = audio.channels[0][offset + i];
                const float inR = channels > 1 ? audio.channels[1][offset + i] : inL;

                float outL = 0.0f;
                float outR = 0.0f;

                if (!wetActive) {
                    outL = inL * outGain_;
                    outR = inR * outGain_;
                } else {
                    float wl = scratchL_[static_cast<std::size_t>(i)];
                    float wr = scratchR_[static_cast<std::size_t>(i)];

                    lowCut_.process(wl, wr);
                    highCut_.process(wl, wr);
                    tiltLow_.process(wl, wr);
                    tiltHigh_.process(wl, wr);

                    if (modActive_) {
                        float lL = 0.0f, lR = 0.0f;
                        modShapeSample(lL, lR);
                        const float mL = std::max(1.0f, 4.0f + modDepthSamples_ * lL);
                        const float mR = std::max(1.0f, 4.0f + modDepthSamples_ * lR);
                        const float dl = modL_.read(mL);
                        const float dr = modR_.read(mR);
                        modL_.write(wl);
                        modR_.write(wr);
                        wl = dl;
                        wr = dr;
                    } else {
                        // Keep the line primed without the sine/read cost.
                        modL_.write(wl);
                        modR_.write(wr);
                    }

                    if (characterActive_) {
                        wl = applyCharacter(wl, 0, charProfile_);
                        wr = applyCharacter(wr, 1, charProfile_);
                    }

                    if (std::abs(width_ - 1.0f) > 1.0e-4f) {
                        const float mid = (wl + wr) * 0.5f;
                        const float side = (wl - wr) * 0.5f * width_;
                        wl = mid + side;
                        wr = mid - side;
                    }

                    wl = std::clamp(wl * outGain_, -4.0f, 4.0f);
                    wr = std::clamp(wr * outGain_, -4.0f, 4.0f);

                    outL = inL * (1.0f - mix_) + wl * mix_;
                    outR = inR * (1.0f - mix_) + wr * mix_;
                }

                outL = std::isfinite(outL) ? outL : 0.0f;
                outR = std::isfinite(outR) ? outR : 0.0f;

                audio.channels[0][offset + i] = outL;
                if (channels > 1) audio.channels[1][offset + i] = outR;

                peakL = std::max(peakL, std::fabs(outL));
                peakR = std::max(peakR, std::fabs(outR));
                scope_.write(outL, outR);
            }
        }

        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
    }

    // --------------------------------------------------------------- params --
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);

        // IR shape and quality rebuild the convolution on the background
        // worker. The parameter thread only sets a flag and wakes it, so a
        // parameter storm can never block on an FFT; requests coalesce and an
        // unchanged shape is a no-op inside the worker.
        if (index == kIrLength || index == kReverseIr || index == kNormalise ||
            index == kQuality || index == kIrAttack || index == kIrDecay ||
            index == kIrBalance) {
            requestIrRebuild();
        }
        // The factory IR is built lazily on first convolution use (index 0).
        // The Space shell defers this parameter to the message thread.
        if (index == kAlgorithm && plainValue < 0.5f) ensureFactoryIr();
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- state --
    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
        // loadState may rewrite the path from another thread: copy under lock.
        std::string path;
        {
            std::lock_guard lock(irMutex_);
            path = irPath_;
        }
        writer.writeString(path);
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
                const float plain = params_.denormalise(index, normalised);
                targets_[static_cast<std::size_t>(index)].store(plain,
                                                               std::memory_order_relaxed);
                // Do not touch the smoother here: loadState can run on another
                // thread while process() reads it. The audio thread's
                // updateControl() picks the target up (TSan: data race).
            }
        }

        if (reader.remaining() > 0) {
            std::string_view path;
            if (reader.readString(path)) irPath_ = std::string(path);
        }

        if (prepared_ && (convolutionSelected() || !irPath_.empty())) {
            {
                std::lock_guard lock(irMutex_);
                reloadIrSourceLocked();
            }
            rebuildIrSync();
        }
        return true;
    }

  private:
    // ------------------------------------------------------------ IR build --
    // Diffuse hall IR: a 30 ms raised-cosine build-up (not a direct spike),
    // exponential decay (~2.2 s RT60), decorrelated L/R noise and a
    // time-varying low pass that mimics air absorption in the tail.
    void buildFactoryIr() {
        const double rate = sampleRate_ > 0.0 ? sampleRate_ : kDefaultSampleRate;
        constexpr double kLengthSeconds = 1.8;
        constexpr double kTau = 0.32;
        constexpr double kAttackSeconds = 0.080;
        const int frames =
            std::max(1, static_cast<int>(std::llround(rate * kLengthSeconds)));
        irRawL_.assign(static_cast<std::size_t>(frames), 0.0f);
        irRawR_.assign(static_cast<std::size_t>(frames), 0.0f);

        std::uint32_t rngL = 0x12345678u;
        std::uint32_t rngR = 0x9abcdef0u;
        float lpL = 0.0f;
        float lpR = 0.0f;

        auto next = [](std::uint32_t& state) noexcept {
            state = state * 1664525u + 1013904223u;
            return static_cast<float>((state >> 8) & 0xffffffu) * (1.0f / 8388608.0f) - 1.0f;
        };

        for (int i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / rate;
            const double progress = std::min(1.0, t / kLengthSeconds);
            const float cutoff = static_cast<float>(
                6000.0 * std::pow(2000.0 / 6000.0, progress));
            const float coeff = 1.0f - std::exp(
                -2.0f * kPi * cutoff / static_cast<float>(rate));
            lpL += coeff * (next(rngL) - lpL);
            lpR += coeff * (next(rngR) - lpR);

            float envelope = static_cast<float>(std::exp(-t / kTau));
            if (t < kAttackSeconds) {
                const float a = static_cast<float>(t / kAttackSeconds);
                envelope *= 0.5f - 0.5f * std::cos(kPi * a);
            }
            irRawL_[static_cast<std::size_t>(i)] = lpL * envelope;
            irRawR_[static_cast<std::size_t>(i)] = lpR * envelope;
        }
    }

    int partitionSizeForQuality() const noexcept {
        const float quality =
            targets_[static_cast<std::size_t>(kQuality)].load(std::memory_order_relaxed);
        if (quality < 0.5f) return 128;
        if (quality < 1.5f) return 256;
        return 512;
    }

    int quantisedIrPercent() const noexcept {
        const float percent =
            targets_[static_cast<std::size_t>(kIrLength)].load(std::memory_order_relaxed);
        return static_cast<int>(std::lround(std::clamp(percent, 10.0f, 100.0f)));
    }

    bool irShapeChanged() const noexcept {
        return builtPercent_ != quantisedIrPercent() ||
               builtQuality_ != partitionSizeForQuality() ||
               builtReverse_ !=
                   (targets_[static_cast<std::size_t>(kReverseIr)].load(
                        std::memory_order_relaxed) > 0.5f) ||
               builtNormalise_ !=
                   (targets_[static_cast<std::size_t>(kNormalise)].load(
                        std::memory_order_relaxed) > 0.5f) ||
               builtAttack_ != plain(kIrAttack) || builtDecay_ != plain(kIrDecay) ||
               builtBalance_ != plain(kIrBalance);
    }

    void rememberIrShape() noexcept {
        builtSourceVersion_ = irSourceVersion_.load(std::memory_order_acquire);
        // (called only after a successful publish)
        builtPercent_ = quantisedIrPercent();
        builtQuality_ = partitionSizeForQuality();
        builtReverse_ =
            targets_[static_cast<std::size_t>(kReverseIr)].load(std::memory_order_relaxed) > 0.5f;
        builtNormalise_ =
            targets_[static_cast<std::size_t>(kNormalise)].load(std::memory_order_relaxed) > 0.5f;
        builtAttack_ = plain(kIrAttack);
        builtDecay_ = plain(kIrDecay);
        builtBalance_ = plain(kIrBalance);
    }

    // ------------------------------------------------------- IR publication --
    // Lock order: rebuildMutex_ -> irMutex_. Parameter changes take neither;
    // they only wake the worker.

    // A rebuild is only needed when the shape or the source actually changed.
    // Caller holds rebuildMutex_.
    bool irBuildNeeded() const {
        return irShapeChanged() ||
               builtSourceVersion_ != irSourceVersion_.load(std::memory_order_acquire);
    }

    // Message thread: source loads and prepare need the result immediately.
    void rebuildIrSync() {
        std::lock_guard rebuild(rebuildMutex_);
        for (int attempt = 0; attempt < 3; ++attempt) {
            if (!irBuildNeeded()) return;
            if (rebuildEngine()) {
                rememberIrShape();
                return;
            }
        }
    }

    // Audio-thread safe in the Overlay Space copy: only an atomic store (the
    // worker polls, so no condition-variable wake is issued from the callback).
    void requestIrRebuild() {
        if (!prepared_) return;
        irRequest_.store(true, std::memory_order_release);
    }

    void startIrWorker() {
        std::lock_guard lock(irRequestMutex_);
        if (irWorker_.joinable()) return;
        irQuit_ = false;
        irWorker_ = std::thread([this] { irWorkerLoop(); });
    }

    void stopIrWorker() {
        {
            std::lock_guard lock(irRequestMutex_);
            irQuit_ = true;
        }
        irWake_.notify_all();
        if (irWorker_.joinable()) irWorker_.join();
    }

    void irWorkerLoop() {
        std::unique_lock lock(irRequestMutex_);
        while (true) {
            // Bounded wait: the audio thread may only set the atomic flag, so
            // the worker polls instead of expecting a notify from the callback.
            irWake_.wait_for(lock, std::chrono::milliseconds(50), [this] {
                return irQuit_ || irRequest_.load(std::memory_order_acquire);
            });
            if (irQuit_) return;
            irRequest_.store(false, std::memory_order_release);
            lock.unlock();

            bool retry = false;
            {
                // Coalesced: many requests during one build collapse into one
                // more pass with the latest values.
                std::lock_guard rebuild(rebuildMutex_);
                if (irBuildNeeded()) {
                    if (rebuildEngine()) {
                        rememberIrShape();
                    } else {
                        retry = true; // source changed mid-build
                    }
                }
            }
            if (retry) requestIrRebuild();

            lock.lock();
        }
    }

    // Altiverb-style IR shaping, applied to the copy the convolution loads:
    // attack fade-in, temporal decay trim, and an early/late balance. Runs on
    // the IR worker, never on the audio thread.
    void applyIrShape(std::vector<float>& l, std::vector<float>& r, int frames) const {
        if (frames <= 0) return;
        const float sr = static_cast<float>(sampleRate_ > 0.0 ? sampleRate_ : kDefaultSampleRate);
        const float attackMs = plain(kIrAttack);
        const float decayPct = plain(kIrDecay);
        const float balance = plain(kIrBalance);

        const int attackSamples = std::clamp(
            static_cast<int>(attackMs * 0.001f * sr), 0, frames);
        const float decayK = (50.0f - decayPct) / 50.0f; // >0 shortens, <0 lengthens
        const float splitSample = 0.060f * sr;           // early/late split at 60 ms
        const float balanceDb = balance * 0.12f;         // -12..+12 dB
        const float earlyGain = std::pow(10.0f, -balanceDb / 20.0f);
        const float lateGain = std::pow(10.0f, balanceDb / 20.0f);

        for (int i = 0; i < frames; ++i) {
            const float t = static_cast<float>(i) / sr;
            float gain = std::clamp(std::exp(-t * decayK * 1.5f), 0.0f, 4.0f);
            if (i < attackSamples) {
                const float a = static_cast<float>(i) / static_cast<float>(attackSamples);
                gain *= 0.5f - 0.5f * std::cos(kPi * a); // raised-cosine fade-in
            }
            gain *= i < splitSample ? earlyGain : lateGain;
            l[static_cast<std::size_t>(i)] *= gain;
            r[static_cast<std::size_t>(i)] *= gain;
        }
    }

    // Caller holds rebuildMutex_. Returns true when the result was published;
    // a stale build is dropped so it can never overwrite a newer IR.
    bool rebuildEngine() {
        if (!prepared_) return false;

        std::vector<float> sourceL;
        std::vector<float> sourceR;
        std::uint64_t sourceVersion = 0;
        {
            std::lock_guard lock(irMutex_);
            sourceL = irRawL_;
            sourceR = irRawR_;
            sourceVersion = irSourceVersion_.load(std::memory_order_relaxed);
        }

        auto engine = std::make_unique<dsp::Convolution>();
        engine->prepare(partitionSizeForQuality());

        const int framesTotal = static_cast<int>(sourceL.size());
        int frames = 0;
        if (framesTotal > 0) {
            const float fraction = static_cast<float>(quantisedIrPercent()) * 0.01f;
            frames = static_cast<int>(std::llround(static_cast<double>(framesTotal) *
                                                  static_cast<double>(fraction)));
            frames = std::clamp(frames, 1, framesTotal);

            const bool normalise =
                targets_[static_cast<std::size_t>(kNormalise)].load(std::memory_order_relaxed) >
                0.5f;
            const bool reverse =
                targets_[static_cast<std::size_t>(kReverseIr)].load(std::memory_order_relaxed) >
                0.5f;

            applyIrShape(sourceL, sourceR, frames);
            engine->loadIr(sourceL.data(), sourceR.data(), frames, normalise, reverse);
        }

        {
            std::lock_guard lock(irMutex_);
            if (irSourceVersion_.load(std::memory_order_acquire) != sourceVersion) {
                return false; // a newer IR landed while building; the next request wins
            }
            // Publish: the audio thread sees either the old or the new engine,
            // never a partial one. The old engine is freed after the epoch moves.
            dsp::Convolution* previous =
                convActive_.exchange(engine.release(), std::memory_order_acq_rel);
            if (previous) {
                retired_.push_back({previous, audioEpoch_.load(std::memory_order_acquire)});
            }
            collectRetired();
            updateIrEnvelope(sourceL, sourceR, frames);
        }
        return true;
    }

    // 256-point peak envelope of the effective IR for the UI graph. Takes the
    // source snapshot, not the live vectors: a concurrent IR load may have
    // replaced them with a shorter one.
    void updateIrEnvelope(const std::vector<float>& left, const std::vector<float>& right,
                          int frames) {
        constexpr int kPoints = 256;
        irEnvelope_.fill(0.0f);
        frames = std::min(frames, static_cast<int>(std::min(left.size(), right.size())));
        if (frames < 1) return;

        float peak = 0.0f;
        for (int point = 0; point < kPoints; ++point) {
            const int begin = (point * frames) / kPoints;
            const int end = std::min(frames, std::max(begin + 1, ((point + 1) * frames) / kPoints));
            float maximum = 0.0f;
            for (int i = begin; i < end; ++i) {
                maximum = std::max({maximum, std::fabs(left[static_cast<std::size_t>(i)]),
                                    std::fabs(right[static_cast<std::size_t>(i)])});
            }
            irEnvelope_[static_cast<std::size_t>(point)] = maximum;
            peak = std::max(peak, maximum);
        }
        if (peak > 1.0e-9f) {
            for (auto& value : irEnvelope_) value = std::clamp(value / peak, 0.0f, 1.0f);
        }
    }

    bool convolutionSelected() const noexcept {
        // Algorithm 0 is Convolution, 1 is Nexus.
        return targets_[static_cast<std::size_t>(kAlgorithm)].load(
                   std::memory_order_relaxed) < 0.5f;
    }

    // Message thread: build the factory IR the first time convolution is
    // selected (nothing to do for a user-loaded IR).
    void ensureFactoryIr() {
        if (!irPath_.empty()) return;
        bool rebuild = false;
        {
            std::lock_guard lock(irMutex_);
            if (irRawL_.empty()) {
                buildFactoryIr();
                irName_ = "Factory IR";
                irSourceVersion_.fetch_add(1, std::memory_order_release);
                rebuild = true;
            }
        }
        if (rebuild) rebuildIrSync();
    }

    void reloadIrSourceLocked() {
        if (!irPath_.empty()) {
            dsp::IrFile file = dsp::loadWav(irPath_);
            if (file.ok()) {
                irRawL_ = dsp::resample(file.left, file.sampleRate, sampleRate_);
                irRawR_ = dsp::resample(file.right, file.sampleRate, sampleRate_);
                irName_ = baseName(irPath_);
                irSourceVersion_.fetch_add(1, std::memory_order_release);
                return;
            }
        }
        buildFactoryIr();
        irName_ = "Factory IR";
        irSourceVersion_.fetch_add(1, std::memory_order_release);
    }

    static std::string baseName(const std::string& path) {
        const std::size_t slash = path.find_last_of("\\/");
        return slash == std::string::npos ? path : path.substr(slash + 1);
    }

    static std::string jsonEscaped(const std::string& text) {
        std::string out;
        out.reserve(text.size() + 8);
        for (const char c : text) {
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (static_cast<unsigned char>(c) < 0x20) {
                out += ' ';
            } else {
                out += c;
            }
        }
        return out;
    }

    // ----------------------------------------------------------- per-block --
    // Nexus FDN path. Overlay's predelay / low-high cut / width / mod rate and
    // depth / mix / output are shared; the remaining Nexus controls are the
    // appended params. Every smoother is advanced exactly once per block.
    void processNexus(const AudioBlock& audio, int channels) noexcept {
        for (int p = 0; p < kNumParams; ++p) {
            smoothed_[static_cast<std::size_t>(p)].setTarget(
                targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed));
        }
        auto next = [this](int index) {
            return smoothed_[static_cast<std::size_t>(index)].next();
        };

        const CharacterProfile ch = characterProfile();
        const bool characterActive = ch.satDrive > 0.0f || ch.toneCutHz < 19900.0f;
        const float userMix = std::clamp(next(kMix), 0.0f, 1.0f);
        const float userOutDb = next(kOutput);
        const float outGain = std::pow(10.0f, userOutDb * 0.05f);
        const int modShape = std::clamp(static_cast<int>(plain(kModShape)), 0, 2);

        nexus::Settings s;
        s.mode = std::clamp(static_cast<int>(next(kSpace)), 0, 3);
        s.size = next(kSize);
        s.decay = next(kDecay);
        s.damping = std::clamp(next(kDamping) * ch.dampingMul, 0.0f, 100.0f);
        s.preDelay = next(kPredelay);
        s.diffusion = std::clamp(next(kDiffusion) * ch.diffusionMul, 0.0f, 100.0f);
        s.early = next(kEarly);
        s.modDepth = std::clamp(next(kModDepth) * 100.0f * ch.modMul, 0.0f, 100.0f);
        s.modRate = next(kModRate);
        s.stereo = next(kStereo);
        s.width = next(kWidth);
        s.eqLow = next(kEqLow);
        s.eqMid = next(kEqMid);
        s.eqHigh = std::clamp(next(kEqHigh) + ch.tiltDb, -12.0f, 12.0f);
        s.lowCut = next(kLowCut);
        s.highCut = next(kHighCut);
        s.mix = 1.0f;      // pure wet: the dry/wet mix is applied below
        s.outputDb = 0.0f; // and so is the output gain
        s.freeze = next(kFreeze) > 0.5f;

        float* left = audio.channels[0];
        float* right = channels > 1 ? audio.channels[1] : nullptr;
        const int n = audio.numFrames;

        if (userMix <= 1.0e-4f && !s.freeze) {
            // Mixed out: the FDN output is unused, so don't run it. Re-entry
            // resets the tail instead of replaying stale audio.
            reverbIdle_ = true;
            float idlePeakL = 0.0f;
            float idlePeakR = 0.0f;
            for (int i = 0; i < n; ++i) {
                left[i] *= outGain;
                if (right != nullptr) right[i] *= outGain;
                idlePeakL = std::max(idlePeakL, std::fabs(left[i]));
                idlePeakR = std::max(idlePeakR,
                                    std::fabs(right != nullptr ? right[i] : left[i]));
                scope_.write(left[i], right != nullptr ? right[i] : left[i]);
            }
            meters_.setValue(meterL_, 20.0f * std::log10(std::max(idlePeakL, 1e-6f)));
            meters_.setValue(meterR_, 20.0f * std::log10(std::max(idlePeakR, 1e-6f)));
            return;
        }
        if (reverbIdle_) {
            nexusEngine_.reset();
            reverbIdle_ = false;
        }

        for (int i = 0; i < n; ++i) {
            scratchL_[static_cast<std::size_t>(i)] = left[i];
            scratchR_[static_cast<std::size_t>(i)] = right != nullptr ? right[i] : left[i];
        }

        nexusEngine_.process(left, right, n, s);

        const float modDepthSamples =
            (s.modDepth * 0.01f) * 0.0025f * static_cast<float>(sampleRate_);
        const bool modActive = modShape != 0 && modDepthSamples >= 1.0f;
        float peakL = 0.0f;
        float peakR = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float dryL = scratchL_[static_cast<std::size_t>(i)];
            const float dryR = scratchR_[static_cast<std::size_t>(i)];
            float wetL = left[i];
            float wetR = right != nullptr ? right[i] : left[i];
            if (characterActive) {
                wetL = applyCharacter(wetL, 0, ch);
                wetR = applyCharacter(wetR, 1, ch);
            }

            // Extra shaped modulation only when the user leaves sine: the FDN
            // keeps its own internal modulation for the default sound.
            if (modActive) {
                float lL = 0.0f, lR = 0.0f;
                modShapeSample(lL, lR);
                const float mL = std::max(1.0f, 4.0f + modDepthSamples * lL);
                const float mR = std::max(1.0f, 4.0f + modDepthSamples * lR);
                const float dl = modL_.read(mL);
                const float dr = modR_.read(mR);
                modL_.write(wetL);
                modR_.write(wetR);
                wetL = dl;
                wetR = dr;
            }

            const float outL = (dryL * (1.0f - userMix) + wetL * userMix) * outGain;
            const float outR = (dryR * (1.0f - userMix) + wetR * userMix) * outGain;
            left[i] = std::isfinite(outL) ? outL : 0.0f;
            const float finalR = std::isfinite(outR) ? outR : 0.0f;
            if (right != nullptr) right[i] = finalR;
            peakL = std::max(peakL, std::fabs(left[i]));
            peakR = std::max(peakR, std::fabs(right != nullptr ? right[i] : left[i]));
            scope_.write(left[i], right != nullptr ? right[i] : left[i]);
        }

        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1e-6f)));
    }

    // --------------------------------------------------- space character --
    // VintageVerb-style colour profiles: they retune damping, diffusion,
    // modulation, tilt and saturation without moving the user's controls.
    static constexpr float kPi = 3.14159265358979323846f;

    struct CharacterProfile {
        float dampingMul = 1.0f;
        float diffusionMul = 1.0f;
        float modMul = 1.0f;
        float tiltDb = 0.0f;
        float satDrive = 0.0f;
        float toneCutHz = 20000.0f;
    };

    float plain(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    CharacterProfile characterProfile() const noexcept {
        switch (std::clamp(static_cast<int>(plain(kCharacter)), 0, 5)) {
            case 0: return {1.15f, 0.95f, 0.70f, -1.0f, 0.12f, 16000.0f}; // Vintage
            case 1: return {1.45f, 1.10f, 1.20f, -2.0f, 0.30f, 12000.0f}; // 70s
            case 2: return {0.80f, 1.20f, 1.50f, 1.0f, 0.18f, 18000.0f};  // 80s
            case 4: return {1.80f, 0.85f, 0.80f, -3.0f, 0.90f, 9000.0f};  // Dirty
            case 5: return {2.40f, 0.70f, 1.40f, -6.0f, 0.50f, 5500.0f};  // Lo-Fi
            default: return {};                                          // Modern
        }
    }

    float applyCharacter(float x, int channel, const CharacterProfile& ch) noexcept {
        if (ch.satDrive > 0.0f) x += ch.satDrive * (std::tanh(x * 2.0f) - x);
        if (ch.toneCutHz < 19900.0f) {
            const float coeff = 1.0f - std::exp(
                -2.0f * kPi * ch.toneCutHz / static_cast<float>(sampleRate_));
            charLpState_[channel] += coeff * (x - charLpState_[channel]);
            x = charLpState_[channel];
        }
        return x;
    }

    // Sine reproduces the original two-LFO modulation; Random and Chorus give
    // the convolution path the extra shapes.
    void modShapeSample(float& l, float& r) noexcept {
        const int shape = std::clamp(static_cast<int>(plain(kModShape)), 0, 2);
        const float phase = static_cast<float>(modPhase_);
        if (shape == 0) {
            l = std::sin(2.0f * kPi * phase);
            r = std::sin(2.0f * kPi * (phase + 0.25f));
        } else if (shape == 1) {
            if (--modRandomCountdown_ <= 0) {
                for (int c = 0; c < 2; ++c) {
                    modRng_ = modRng_ * 1664525u + 1013904223u;
                    modRandomTarget_[c] =
                        static_cast<float>((modRng_ >> 8) & 0xFFFFu) / 32768.0f - 1.0f;
                }
                modRandomCountdown_ = std::max(
                    1, static_cast<int>(sampleRate_ / (std::max(0.05f, modRateHz_) * 8.0f)));
            }
            for (int c = 0; c < 2; ++c)
                modRandom_[c] += (modRandomTarget_[c] - modRandom_[c]) * 0.002f;
            l = modRandom_[0];
            r = modRandom_[1];
        } else {
            l = 0.65f * std::sin(2.0f * kPi * phase) +
                0.35f * std::sin(2.0f * kPi * phase * 1.37f);
            r = 0.65f * std::sin(2.0f * kPi * (phase + 0.25f)) +
                0.35f * std::sin(2.0f * kPi * (phase + 0.25f) * 1.37f + 1.7f);
        }
        modPhase_ += static_cast<double>(modRateHz_) / sampleRate_;
        if (modPhase_ >= 1.0) modPhase_ -= 1.0;
    }

    void updateControl() noexcept {
        for (int p = 0; p < kNumParams; ++p) {
            smoothed_[static_cast<std::size_t>(p)].setTarget(
                targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed));
        }

        (void) smoothed_[kIrLength].next();

        const float predelayMs = smoothed_[kPredelay].next();
        predelaySamples_ = std::max(0.0f, predelayMs * 0.001f * static_cast<float>(sampleRate_));
        predelayActive_ = predelaySamples_ >= 1.0f;

        const float lowCut = smoothed_[kLowCut].next();
        const float highCut = smoothed_[kHighCut].next();
        const float tilt = smoothed_[kTilt].next();
        const float modRate = smoothed_[kModRate].next();
        const float modDepth = smoothed_[kModDepth].next();

        charProfile_ = characterProfile();
        characterActive_ = charProfile_.satDrive > 0.0f || charProfile_.toneCutHz < 19900.0f;
        modRateHz_ = modRate;

        width_ = std::clamp(smoothed_[kWidth].next(), 0.0f, 2.0f);
        mix_ = std::clamp(smoothed_[kMix].next(), 0.0f, 1.0f);
        outGain_ = std::pow(10.0f, smoothed_[kOutput].next() * 0.05f);

        modDepthSamples_ = modDepth * charProfile_.modMul * 0.0025f *
                           static_cast<float>(sampleRate_);
        modActive_ = modDepthSamples_ >= 1.0f;

        if (std::abs(lowCut - lastLowCut_) > 1.0e-4f) {
            lowCut_.set(dsp::FilterType::highPass, sampleRate_, lowCut, 0.707, 0.0);
            lastLowCut_ = lowCut;
        }
        if (std::abs(highCut - lastHighCut_) > 1.0e-4f) {
            highCut_.set(dsp::FilterType::lowPass, sampleRate_, highCut, 0.707, 0.0);
            lastHighCut_ = highCut;
        }
        if (std::abs(tilt - lastTilt_) > 1.0e-4f ||
            std::abs(charProfile_.tiltDb - lastTiltDb_) > 1.0e-4f) {
            const float tiltDb = tilt * 6.0f + charProfile_.tiltDb;
            tiltLow_.set(dsp::FilterType::lowShelf, sampleRate_, 700.0, 0.707,
                         static_cast<double>(-tiltDb));
            tiltHigh_.set(dsp::FilterType::highShelf, sampleRate_, 700.0, 0.707,
                          static_cast<double>(tiltDb));
            lastTilt_ = tilt;
            lastTiltDb_ = charProfile_.tiltDb;
        }
        (void)modRate;
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;

    std::array<synth_foundation::SmoothedValue, kNumParams> smoothed_{};
    std::array<std::atomic<float>, kNumParams> targets_{};

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
    bool prepared_ = false;

    // Lock-free convolution publication. The audio thread loads convActive_
    // once per block; the message thread exchanges it and only frees a retired
    // engine once audioEpoch_ has moved past the epoch it was retired in.
    struct RetiredEngine {
        dsp::Convolution* engine;
        std::uint64_t epoch;
    };
    std::atomic<dsp::Convolution*> convActive_{nullptr};
    std::vector<RetiredEngine> retired_; // guarded by irMutex_
    std::atomic<std::uint64_t> audioEpoch_{0};

    // Serialises complete rebuilds between the worker and message-thread
    // source loads. Never taken by paramChanged or process.
    std::mutex rebuildMutex_;
    std::thread irWorker_;
    std::mutex irRequestMutex_;
    std::condition_variable irWake_;
    std::atomic<bool> irRequest_{false};
    bool irQuit_ = false;

    void collectRetired() {
        const std::uint64_t epoch = audioEpoch_.load(std::memory_order_acquire);
        auto it = retired_.begin();
        while (it != retired_.end()) {
            if (it->epoch != epoch) {
                delete it->engine;
                it = retired_.erase(it);
            } else {
                ++it;
            }
        }
    }

    dsp::StereoBiquad lowCut_;
    dsp::StereoBiquad highCut_;
    dsp::StereoBiquad tiltLow_;
    dsp::StereoBiquad tiltHigh_;

    nexus::Engine nexusEngine_;


    dsp::DelayLine predelayL_;
    dsp::DelayLine predelayR_;
    dsp::DelayLine modL_;
    dsp::DelayLine modR_;

    std::vector<float> scratchL_;
    std::vector<float> scratchR_;
    std::vector<float> irRawL_;
    std::vector<float> irRawR_;
    std::string irPath_;
    std::string irName_ = "Factory IR";
    std::array<float, 256> irEnvelope_{};

    // Guards the IR source data and the convolution swap against the UI
    // thread (file actions) and the host automation thread. Never taken on
    // the audio thread.
    mutable std::mutex irMutex_;

    float outGain_ = 1.0f;
    float mix_ = 0.25f;
    float width_ = 1.0f;
    float predelaySamples_ = 0.0f;
    float modDepthSamples_ = 0.0f;
    bool predelayActive_ = false;
    bool modActive_ = false;
    float lastLowCut_ = -1.0f;
    float lastHighCut_ = -1.0f;
    float lastTilt_ = -2.0f;
    CharacterProfile charProfile_{};
    bool characterActive_ = false;
    bool reverbIdle_ = false;
    float charLpState_[2] {};
    float lastTiltDb_ = 0.0f;
    double modPhase_ = 0.0;
    float modRateHz_ = 0.3f;
    float modRandom_[2] {};
    float modRandomTarget_[2] {};
    int modRandomCountdown_ = 0;
    std::uint32_t modRng_ = 0x12345678u;

    // Guarded by rebuildMutex_.
    std::uint64_t builtSourceVersion_ = 0;
    int builtPercent_ = -1;
    int builtQuality_ = -1;
    bool builtReverse_ = false;
    bool builtNormalise_ = false;
    float builtAttack_ = 0.0f;
    float builtDecay_ = 50.0f;
    float builtBalance_ = 0.0f;
    // Bumped whenever irRawL_/irRawR_ change (guarded by irMutex_).
    std::atomic<std::uint64_t> irSourceVersion_{0};
};

} // namespace opk::plugins
