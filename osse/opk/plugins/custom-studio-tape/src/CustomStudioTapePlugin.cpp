#include "CustomStudioTapePlugin.h"

#include <chrono>
#include <cstring>

#include "dsp/Performance.h"

namespace opk::plugins {
namespace {

constexpr int kSlotParamBase = CustomStudioTapePlugin::kChassis;

/* Speeds and standards in the order the source APVTS stores them. */
constexpr double kSpeedValues[4] = { 3.75, 7.5, 15.0, 30.0 };
constexpr const char* kEqStandards[4] = { "nab", "iec", "ccir", "aes" };

/* The source processor's kSlotOrder. */
const std::vector<std::string> kChainOrder {
    "chassis", "transport", "preampIn", "eraseHead", "recordHead",
    "tapeFormula", "capstan", "playHead", "preampOut", "meterBridge",
    "knobSet"
};

float clampToRange(const ParamInfo& info, float value) {
    return info.clamp(value);
}

} // namespace

const std::vector<std::string>& CustomStudioTapePlugin::chainSlotOrder() { return kChainOrder; }

CustomStudioTapePlugin::CustomStudioTapePlugin() {
    tape::perf::registerInstance();

    static_assert(opk::generated::kCustomStudioTapeParams.size() == kNumParams,
                  "params.json and the Param enum are out of sync");
    opk::generated::registerCustomStudioTapeParams(params_);
    opk::generated::registerCustomStudioTapeMeters(meters_);

    meterVuL_ = meters_.find("vu.l");
    meterVuR_ = meters_.find("vu.r");
    meterPeakL_ = meters_.find("peak.l");
    meterPeakR_ = meters_.find("peak.r");

    for (int i = 0; i < kNumParams; ++i) {
        targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                    std::memory_order_relaxed);
    }

    updateRuntimeGlobals();

    const auto& machines = tape::machineData().machines();
    if (machines.is_array()) {
        for (const auto& machine : machines) {
            programNames_.push_back(machine.value("name", std::string("Untitled")));
        }
    }
}

CustomStudioTapePlugin::~CustomStudioTapePlugin() {
    tape::perf::unregisterInstance();
}

const PluginInfo& CustomStudioTapePlugin::info() const noexcept {
    static const PluginInfo kInfo{opk::generated::kPluginName,
                                  opk::generated::kPluginVendor,
                                  opk::generated::kPluginVersion,
                                  opk::generated::kPluginUniqueId,
                                  false};
    return kInfo;
}

// ---------------------------------------------------------------- prepare --

void CustomStudioTapePlugin::prepare(const PrepareContext& context) {
    sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
    blockSize_ = context.maxBlockSize > 0 ? context.maxBlockSize : kDefaultBlockSize;
    channels_ = 2;

    // Generous headroom: hosts occasionally hand a block larger than the one
    // advertised, and the dry path must not run out of room on the audio thread.
    dryBuffer_.setSize(channels_, juce::jmax(8192, blockSize_));
    dryBuffer_.clear();
    dryDelayBuffer_.setSize(channels_, kDryDelaySize);
    dryDelayBuffer_.clear();
    dryDelayWrite_ = 0;

    const float initialGain =
        (float)juce::Decibels::decibelsToGain((double)target(kOutputGainDb));
    const float initialMix = target(kDryWet);

    for (auto& smoother : outputGainSmoothed_) {
        smoother.reset(sampleRate_, 0.02);
        smoother.setCurrentAndTargetValue(initialGain);
    }

    for (auto& smoother : dryWetSmoothed_) {
        smoother.reset(sampleRate_, 0.02);
        smoother.setCurrentAndTargetValue(initialMix);
    }

    updateRuntimeGlobals();

    // Frequency grid for the response visualiser (log 20 Hz .. 20 kHz).
    {
        std::array<float, 96> grid{};
        for (int i = 0; i < static_cast<int>(grid.size()); ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(grid.size() - 1);
            grid[static_cast<std::size_t>(i)] = 20.0f * std::pow(1000.0f, t);
        }
        response_.setFrequencyGrid(grid.data(), static_cast<int>(grid.size()));
    }

    // Audio is suspended here: every retired chain can go.
    prepared_ = true;
    collectRetired(true);
    rebuildChain();
    publishResponse();
}

void CustomStudioTapePlugin::reset() {
    if (activeChain_) {
        for (auto& component : activeChain_->components) {
            if (component) component->reset();
        }
    }

    dryDelayWrite_ = 0;
    if (dryDelayBuffer_.getNumSamples() > 0) dryDelayBuffer_.clear();
    if (dryBuffer_.getNumSamples() > 0) dryBuffer_.clear();

    silentBlocks_ = 0;
    silenceGated_ = false;

    vuLeft_ = vuRight_ = -20.0f;
    peakLeft_ = peakRight_ = 0.0f;

    for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
    scope_.clear();
}

int CustomStudioTapePlugin::latencySamples() const {
    return reportedLatency_.load(std::memory_order_relaxed);
}

// ------------------------------------------------------------------ chain --

bool CustomStudioTapePlugin::isStructural(ParamIndex index) noexcept {
    return (index >= kChassis && index <= kKnobSet) || index == kTapeSpeed ||
           index == kEqStandard || index == kOversampling || index == kEngine ||
           index == kNeuralTape || index == kRole || index == kPerformance;
}

nlohmann::json CustomStudioTapePlugin::buildGlobals() const {
    nlohmann::json globals = nlohmann::json::object();

    globals["inputGainDb"] = target(kInputGainDb);
    globals["outputGainDb"] = target(kOutputGainDb);
    globals["bias"] = target(kBias);
    globals["drive"] = target(kDrive);
    globals["headroom"] = target(kHeadroom);
    globals["wowFlutter"] = target(kWowFlutter);
    globals["noise"] = target(kNoise);
    globals["crosstalk"] = target(kCrosstalk);
    globals["printThrough"] = target(kPrintThrough);
    globals["dryWet"] = target(kDryWet);

    globals["engine"] = target(kEngine) < 0.5f ? "modular" : "neural";
    globals["neuralTape"] = target(kNeuralTape) < 0.5f ? "maxell" : "scotch";
    globals["tapeSpeed"] = kSpeedValues[std::clamp(targetIndex(kTapeSpeed), 0, 3)];
    globals["eqStandard"] = kEqStandards[std::clamp(targetIndex(kEqStandard), 0, 3)];

    globals["glue"] = target(kGlue);
    globals["thd"] = target(kThd);
    globals["analog"] = target(kAnalog);
    globals["sumTracks"] = target(kSumTracks);
    globals["sumTrimDb"] = target(kSumTrimDb);
    globals["thdFlavor"] = target(kThdFlavor);

    // The erase head is a tape-domain stage: in the plugin's live signal path
    // it contributes print-through bleed but must not attenuate the programme
    // material the way a standalone erase measurement does.
    globals["chainMode"] = true;

    return globals;
}

std::shared_ptr<CustomStudioTapePlugin::Chain> CustomStudioTapePlugin::buildChain(
    int oversamplingFactor) const {
    const auto role = tape::perf::roleFromIndex(targetIndex(kRole));
    const auto quality = tape::perf::qualityFromIndex(targetIndex(kPerformance));
    const auto budget = tape::perf::makeBudget(role, quality, oversamplingFactor);

    auto globals = buildGlobals();
    globals["oversampling"] = (double)budget.tapeFactor;
    globals["lineOversampling"] = (double)budget.lineFactor;

    auto chain = std::make_shared<Chain>();

    const auto prepareComponent = [this](std::unique_ptr<tape::TapeComponent> component)
        -> std::unique_ptr<tape::TapeComponent> {
        if (!component) return nullptr;
        component->setRuntimeGlobals(&runtime_);
        component->prepare(sampleRate_, blockSize_, channels_);
        component->reset();
        return component;
    };

    // Neural Capture is a full-machine snapshot: the embedded model already
    // includes the preamps, tape, heads, EQ and hiss. Bypass the modular slots
    // in this mode, but keep the same input/output/mix path.
    //
    // Channel instances stay modular on purpose: the neural capture is a full
    // machine and would defeat the per-track budget.
    if (target(kEngine) >= 0.5f && role != tape::perf::Role::channel) {
        const auto tapeName = target(kNeuralTape) >= 0.5f ? std::string("scotch")
                                                          : std::string("maxell");

        if (auto neural = prepareComponent(tape::makeNeuralCapture(globals, tapeName))) {
            chain->components.push_back(std::move(neural));

            // Neural Capture already includes the machine's play-head EQ and
            // nonlinearity; the demodulated training target left out the
            // transport motion, so re-add the capstan to get wow/flutter back.
            const auto capstanSpec = tape::makeSpecFor(
                "capstan", selectedComponentId(static_cast<int>(kCapstan - kSlotParamBase)));
            if (auto capstan = prepareComponent(tape::ComponentFactory::create(capstanSpec, globals)))
                chain->components.push_back(std::move(capstan));
        }
    } else {
        for (std::size_t slotIndex = 0; slotIndex < kChainOrder.size(); ++slotIndex) {
            const auto& slot = kChainOrder[slotIndex];

            // Channel instances skip transport-owned and cosmetic stages: one
            // master owns wow/flutter, erase, meters and chassis hum.
            if (role == tape::perf::Role::channel) {
                if ((slot == "transport" && !budget.includeTransport) ||
                    (slot == "eraseHead" && !budget.includeEraseHead) ||
                    (slot == "capstan" && !budget.includeCapstan) ||
                    (slot == "meterBridge" && !budget.includeMeterBridge) ||
                    (slot == "chassis" && !budget.includeChassis)) {
                    continue;
                }
            }

            const auto id = selectedComponentId(static_cast<int>(slotIndex));
            auto spec = tape::makeSpecFor(slot, id);
            auto component = prepareComponent(tape::ComponentFactory::create(spec, globals));

            if (!component) continue;

            chain->components.push_back(std::move(component));

            // Tape replay equalisation is a fixed stage after the reproduce
            // head, selected by the eqStandard global.
            if (slot == "playHead") {
                if (auto eq = prepareComponent(tape::makeReplayEq(globals)))
                    chain->components.push_back(std::move(eq));
            }
        }
    }

    // Master role: the summing amplifier and master-tape return after the
    // machine. One instance on the mix bus, so it gets the full chain.
    if (role == tape::perf::Role::master) {
        if (auto master = prepareComponent(tape::makeSummingMaster(globals)))
            chain->components.push_back(std::move(master));
    }

    for (const auto& component : chain->components) {
        if (component) chain->latency += component->latencySamples();
    }

    return chain;
}

void CustomStudioTapePlugin::rebuildChain() {
    if (!prepared_) return;

    collectRetired(false);
    if (static_cast<int>(retired_.size()) >= kMaxRetired) return; // audio thread has not moved on

    const int factor = tape::oversamplingFactorFor(targetIndex(kOversampling));
    auto fresh = buildChain(factor);

    retired_.push_back({std::move(activeChain_), blockCounter_.load(std::memory_order_relaxed) + 2});
    activeChain_ = std::move(fresh);
    activeRaw_.store(activeChain_.get(), std::memory_order_release);
    reportedLatency_.store(activeChain_->latency, std::memory_order_relaxed);

    publishResponse();
}

void CustomStudioTapePlugin::collectRetired(bool force) {
    const auto now = blockCounter_.load(std::memory_order_relaxed);

    for (auto it = retired_.begin(); it != retired_.end();) {
        if (force || it->freeAfterBlock < now) {
            it = retired_.erase(it);
        } else {
            ++it;
        }
    }
}

void CustomStudioTapePlugin::publishResponse() noexcept {
    if (response_.pointCount() == 0) return;

    const double speedIps = kSpeedValues[std::clamp(targetIndex(kTapeSpeed), 0, 3)];
    const std::string standard =
        kEqStandards[std::clamp(targetIndex(kEqStandard), 0, 3)];
    const double tauUs = tape::dsp::replayTauUs(standard, speedIps);
    const double cornerHz =
        tauUs > 0.0 ? 1.0e6 / (juce::MathConstants<double>::twoPi * tauUs) : 24000.0;

    const auto spec = tape::makeSpecFor(
        "playHead", selectedComponentId(static_cast<int>(kPlayHead - kSlotParamBase)));
    const double gapMicrons = spec.getD("gapMicrons", 3.5) * spec.getD("gapLossScale", 1.0);
    const double gapTau = (gapMicrons * 1.0e-6) / juce::jmax(0.01, speedIps * 0.0254);

    const auto normalise = std::sqrt(1.0 + std::pow(1000.0 / juce::jmax(1.0, cornerHz), 2.0));

    for (int i = 0; i < response_.pointCount(); ++i) {
        const double hz = (double) response_.frequency(i);
        const double replay = std::sqrt(1.0 / (1.0 + std::pow(hz / juce::jmax(1.0, cornerHz), 2.0)))
                              * normalise;
        const double x = juce::MathConstants<double>::pi * hz * gapTau;
        const double gap = std::abs(x) < 1.0e-9 ? 1.0 : std::abs(std::sin(x) / x);
        response_.setGainDb(i, (float) (20.0 * std::log10(juce::jmax(1.0e-6, replay * gap))));
    }
}

// -------------------------------------------------------------- parameters --

void CustomStudioTapePlugin::updateRuntimeGlobals() noexcept {
    runtime_.bias.store(target(kBias), std::memory_order_relaxed);
    runtime_.drive.store(target(kDrive), std::memory_order_relaxed);
    runtime_.headroom.store(target(kHeadroom), std::memory_order_relaxed);
    runtime_.wowFlutter.store(target(kWowFlutter), std::memory_order_relaxed);
    runtime_.noise.store(target(kNoise), std::memory_order_relaxed);
    runtime_.crosstalk.store(target(kCrosstalk), std::memory_order_relaxed);
    runtime_.printThrough.store(target(kPrintThrough), std::memory_order_relaxed);
    runtime_.inputGainDb.store(target(kInputGainDb), std::memory_order_relaxed);

    runtime_.glue.store(target(kGlue), std::memory_order_relaxed);
    runtime_.thd.store(target(kThd), std::memory_order_relaxed);
    runtime_.analog.store(target(kAnalog), std::memory_order_relaxed);
    runtime_.sumTracks.store(target(kSumTracks), std::memory_order_relaxed);
    runtime_.sumTrimDb.store(target(kSumTrimDb), std::memory_order_relaxed);
    runtime_.thdFlavour.store(targetIndex(kThdFlavor), std::memory_order_relaxed);
}

void CustomStudioTapePlugin::paramChanged(ParamIndex index, float plainValue) noexcept {
    if (index < 0 || index >= kNumParams) return;

    const float clamped = clampToRange(params_.info(index), plainValue);
    const float previous = targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    targets_[static_cast<std::size_t>(index)].store(clamped, std::memory_order_relaxed);

    updateRuntimeGlobals();

    const bool changed = std::lround(previous) != std::lround(clamped);
    if (isStructural(index) && changed) {
        structuralDirty_.store(false, std::memory_order_relaxed);
        try {
            rebuildChain();
        } catch (...) {
            structuralDirty_.store(true, std::memory_order_relaxed);
        }
    } else if (structuralDirty_.exchange(false, std::memory_order_relaxed)) {
        try {
            rebuildChain();
        } catch (...) {
            structuralDirty_.store(true, std::memory_order_relaxed);
        }
    }
}

float CustomStudioTapePlugin::paramValue(ParamIndex index) const noexcept {
    if (index < 0 || index >= kNumParams) return 0.0f;
    return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
}

// ----------------------------------------------------------------- process --

OPK_NONBLOCKING void CustomStudioTapePlugin::process(const ProcessContext& context,
                                                     const AudioBlock& audio,
                                                     std::span<const Event> events) noexcept {
    const rt::ScopedNoDenormals noDenormals;
    juce::ignoreUnused(context);

    if (!audio.valid()) return;

    blockCounter_.fetch_add(1, std::memory_order_relaxed);

    for (const Event& event : events) {
        if (event.type != EventType::ParamValue || event.param < 0 || event.param >= kNumParams)
            continue;

        const float plain = params_.denormalise(event.param, event.value);
        const float previous = targets_[static_cast<std::size_t>(event.param)].load(
            std::memory_order_relaxed);
        targets_[static_cast<std::size_t>(event.param)].store(plain, std::memory_order_relaxed);

        // Structural changes cannot rebuild the chain on the audio thread. The
        // message-thread paramChanged path performs the rebuild; flag it so the
        // next call there retries even if the host only used sample-accurate
        // parameter queues.
        if (isStructural(event.param) && std::lround(previous) != std::lround(plain))
            structuralDirty_.store(true, std::memory_order_relaxed);
    }

    updateRuntimeGlobals();

    Chain* chain = activeRaw_.load(std::memory_order_acquire);

    const int numSamples = audio.numFrames;

    // Non-owning view over the host buffers: the chain processes in place.
    juce::AudioBuffer<float> buffer(audio.channels, audio.numChannels, 0, numSamples);

    // Hosts do not guarantee finite input, and one NaN would latch every IIR
    // and ADAA state for the rest of the session.
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
        auto* x = buffer.getWritePointer(ch);
        for (int i = 0; i < numSamples; ++i)
            if (!std::isfinite(x[i])) x[i] = 0.0f;
    }

    // Channel-role silence gate: after every tail that can hold audio has
    // flushed, a silent track stops paying for the machine. The dry ring keeps
    // running, so waking up cannot leak stale material.
    const bool gateEnabled = targetIndex(kRole) == 1 && targetIndex(kPerformance) != 2;

    if (gateEnabled) {
        float inputPeak = 0.0f;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
            const auto* x = buffer.getReadPointer(ch);
            for (int i = 0; i < numSamples; ++i)
                inputPeak = juce::jmax(inputPeak, std::abs(x[i]));
        }

        if (inputPeak < 1.0e-5f) {
            ++silentBlocks_;
        } else {
            silentBlocks_ = 0;
            silenceGated_ = false;
        }

        const int chainLatency = chain != nullptr ? chain->latency : 0;
        const int tailSamples = juce::jmax(chainLatency, 4096) + (int)(0.1 * sampleRate_);
        const int flushBlocks = tailSamples / juce::jmax(1, numSamples) + 2;

        if (silentBlocks_ > flushBlocks) silenceGated_ = true;
    } else {
        silentBlocks_ = 0;
        silenceGated_ = false;
    }

    const bool bypassed = target(kBypass) > 0.5f;

    const int drySamples = juce::jmin(numSamples, dryBuffer_.getNumSamples());
    const int dryChannels = juce::jmin(buffer.getNumChannels(), dryBuffer_.getNumChannels());
    const int ringChannels = juce::jmin(buffer.getNumChannels(), dryDelayBuffer_.getNumChannels());
    const int delay = juce::jlimit(0, kDryDelaySize - 1, chain != nullptr ? chain->latency : 0);

    // Capture the input into the latency-compensated dry ring before the chain
    // overwrites the buffer. The dry path is delayed by exactly the wet chain's
    // latency so the mix control cannot comb-filter.
    {
        int write = dryDelayWrite_;

        for (int i = 0; i < drySamples; ++i) {
            for (int ch = 0; ch < ringChannels; ++ch) {
                dryDelayBuffer_.setSample(ch, write, buffer.getSample(ch, i));

                int read = write - delay;
                if (read < 0) read += kDryDelaySize;

                dryBuffer_.setSample(ch, i, dryDelayBuffer_.getSample(ch, read));
            }

            write = (write + 1) % kDryDelaySize;
        }

        dryDelayWrite_ = write;
    }

    juce::MidiBuffer midi;

    if (silenceGated_) {
        buffer.clear();
    } else if (chain != nullptr && !bypassed) {
        const auto start = std::chrono::steady_clock::now();

        for (auto& component : chain->components) {
            if (component) component->process(buffer, midi);
        }

        const auto elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        const auto blockSeconds = (double)numSamples / juce::jmax(1.0, sampleRate_);
        const auto measured = blockSeconds > 0.0 ? (float)(elapsed / blockSeconds) : 0.0f;
        const auto previousLoad = dspLoad_.load(std::memory_order_relaxed);
        dspLoad_.store(previousLoad + 0.1f * (measured - previousLoad),
                       std::memory_order_relaxed);
        tape::perf::publishLoad(measured);

        const auto outputGain =
            (float)juce::Decibels::decibelsToGain((double)target(kOutputGainDb));
        const auto wetAmount = target(kDryWet);

        for (auto& smoother : outputGainSmoothed_) smoother.setTargetValue(outputGain);
        for (auto& smoother : dryWetSmoothed_) smoother.setTargetValue(wetAmount);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
            auto* wet = buffer.getWritePointer(ch);

            if (ch < dryChannels) {
                const auto* d = dryBuffer_.getReadPointer(ch);
                auto& gainSmoother = outputGainSmoothed_[(std::size_t) juce::jmin(ch, 1)];
                auto& mixSmoother = dryWetSmoothed_[(std::size_t) juce::jmin(ch, 1)];

                for (int i = 0; i < drySamples; ++i) {
                    const auto gain = gainSmoother.getNextValue();
                    const auto mix = mixSmoother.getNextValue();
                    wet[i] = gain * (d[i] + mix * (wet[i] - d[i]));
                }
            }

            for (int i = drySamples; i < numSamples; ++i) wet[i] *= outputGain;
        }
    } else {
        // Bypass (or no chain yet): emit the latency-matched dry signal. The
        // host's delay compensation still lines this up with the rest of the
        // session, which is what a bypassed insert is expected to do.
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
            if (ch < dryChannels)
                buffer.copyFrom(ch, 0, dryBuffer_, ch, 0, drySamples);
        }
    }

    // Meter snapshot: 0 VU is aligned to the -18 dBFS reference, and the peak
    // value is linear for the LED bargraph.
    const int meterChannels = juce::jmin(buffer.getNumChannels(), 2);

    if (meterChannels > 0 && numSamples > 0) {
        double sums[2] { 0.0, 0.0 };
        float peaks[2] { 0.0f, 0.0f };

        for (int ch = 0; ch < meterChannels; ++ch) {
            const auto* x = buffer.getReadPointer(ch);

            for (int i = 0; i < numSamples; ++i) {
                const auto v = (double) x[i];
                sums[ch] += v * v;
                peaks[ch] = juce::jmax(peaks[ch], std::abs(x[i]));
            }
        }

        const auto toVu = [](double sum, int n) {
            const auto rms =
                std::sqrt(juce::jmax(1.0e-12, sum / (double) juce::jmax(1, n)));
            return (float) juce::jlimit(-20.0, 3.0, tape::dsp::gainToDb(rms) + 18.0);
        };

        const float vuL = toVu(sums[0], numSamples);
        const float vuR = meterChannels > 1 ? toVu(sums[1], numSamples) : vuL;
        const float peakL = peaks[0];
        const float peakR = meterChannels > 1 ? peaks[1] : peakL;

        vuLeft_ += 0.25f * (vuL - vuLeft_);
        vuRight_ += 0.25f * (vuR - vuRight_);
        peakLeft_ += 0.25f * (peakL - peakLeft_);
        peakRight_ += 0.25f * (peakR - peakRight_);

        meters_.setValue(meterVuL_, vuLeft_);
        meters_.setValue(meterVuR_, vuRight_);
        meters_.setValue(meterPeakL_, (float) juce::Decibels::gainToDecibels((double) peakLeft_));
        meters_.setValue(meterPeakR_, (float) juce::Decibels::gainToDecibels((double) peakRight_));
    }

    for (int i = 0; i < numSamples; ++i) {
        const float left = buffer.getSample(0, i);
        const float right = buffer.getNumChannels() > 1 ? buffer.getSample(1, i) : left;
        scope_.write(left, right);
    }
}

// ---------------------------------------------------------------- programs --

int CustomStudioTapePlugin::numPrograms() const {
    return juce::jmax(1, static_cast<int>(programNames_.size()));
}

const char* CustomStudioTapePlugin::programName(int index) const {
    if (index < 0 || index >= static_cast<int>(programNames_.size())) return nullptr;
    return programNames_[static_cast<std::size_t>(index)].c_str();
}

void CustomStudioTapePlugin::setProgram(int index) {
    const auto& machines = tape::machineData().machines();
    if (index < 0 || index >= static_cast<int>(machines.size()) || index == programIndex_) return;

    programIndex_ = index;

    if (applyMachine(machines[static_cast<std::size_t>(index)])) {
        updateRuntimeGlobals();

        try {
            rebuildChain();
        } catch (...) {
        }
    }
}

bool CustomStudioTapePlugin::setComponentInternal(const std::string& slot, const std::string& id) {
    if (!tape::slots::contains(slot)) return false;

    const auto& order = kChainOrder;
    const auto slotIt = std::find(order.begin(), order.end(), slot);
    if (slotIt == order.end()) return false;

    const auto ids = tape::componentIdsFor(slot);
    const auto idIt = std::find(ids.begin(), ids.end(), id);
    if (idIt == ids.end()) return false;

    const int index = static_cast<int>(kChassis) + static_cast<int>(slotIt - order.begin());
    targets_[static_cast<std::size_t>(index)].store(static_cast<float>(idIt - ids.begin()),
                                                    std::memory_order_relaxed);
    return true;
}

bool CustomStudioTapePlugin::setGlobalInternal(const std::string& key, const nlohmann::json& value) {
    if (key == "tapeSpeed") {
        const int index = tape::indexOfSpeed(value.get<double>());
        targets_[static_cast<std::size_t>(kTapeSpeed)].store((float) index,
                                                            std::memory_order_relaxed);
        return true;
    }

    if (key == "eqStandard") {
        const int index = tape::indexOfEqStandard(value.get<std::string>());
        targets_[static_cast<std::size_t>(kEqStandard)].store((float) index,
                                                             std::memory_order_relaxed);
        return true;
    }

    struct Key {
        const char* name;
        Param param;
    };
    static const Key kNumericKeys[] {
        {"bias", kBias}, {"wowFlutter", kWowFlutter}, {"noise", kNoise},
        {"crosstalk", kCrosstalk}, {"drive", kDrive}, {"headroom", kHeadroom},
        {"printThrough", kPrintThrough},
    };

    for (const auto& entry : kNumericKeys) {
        if (key != entry.name) continue;

        const auto& info = params_.info(entry.param);
        const float v = clampToRange(info, (float) value.get<double>());
        targets_[static_cast<std::size_t>(entry.param)].store(v, std::memory_order_relaxed);
        return true;
    }

    return false;
}

bool CustomStudioTapePlugin::applyMachine(const nlohmann::json& config) {
    if (!config.is_object()) return false;

    bool any = false;

    if (const auto components = config.find("components");
        components != config.end() && components->is_object()) {
        for (const auto& [slot, id] : components->items()) {
            if (setComponentInternal(slot, id.get<std::string>())) any = true;
        }
    }

    if (const auto globals = config.find("globals");
        globals != config.end() && globals->is_object()) {
        for (const auto& [key, value] : globals->items()) {
            if (setGlobalInternal(key, value)) any = true;
        }
    }

    if (const auto name = config.find("name"); name != config.end() && name->is_string())
        machineName_ = name->get<std::string>();

    return any;
}

// ------------------------------------------------------------------- state --

void CustomStudioTapePlugin::saveState(StateWriter& writer) const {
    writer.writeU32(static_cast<std::uint32_t>(kNumParams));
    for (int i = 0; i < kNumParams; ++i) {
        writer.writeU64(params_.stableId(i));
        writer.writeF32(params_.normalise(
            i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
    }

    writer.writeU32(static_cast<std::uint32_t>(juce::jmax(0, programIndex_)));
    writer.writeString(machineName_);
}

bool CustomStudioTapePlugin::loadState(StateReader& reader) {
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

    if (reader.remaining() >= sizeof(std::uint32_t)) {
        std::uint32_t program = 0;
        if (reader.readU32(program)) programIndex_ = static_cast<int>(program);
    }

    if (reader.remaining() > 0) {
        std::string_view name;
        if (reader.readString(name)) machineName_ = std::string(name);
    }

    updateRuntimeGlobals();

    if (prepared_) {
        try {
            rebuildChain();
        } catch (...) {
        }
    }

    return true;
}

// --------------------------------------------------------------- ui extras --

std::string CustomStudioTapePlugin::uiStateJson() {
    nlohmann::json state;
    state["machineName"] = machineName_;
    state["program"] = programIndex_;
    return state.dump();
}

// --------------------------------------------------------------- accessors --

const char* CustomStudioTapePlugin::slotName(int slot) {
    const auto& order = kChainOrder;
    return slot >= 0 && slot < static_cast<int>(order.size()) ? order[static_cast<std::size_t>(slot)].c_str()
                                                              : "";
}

const char* CustomStudioTapePlugin::speedName(int index) {
    static const char* const kNames[4] { "3.75 ips", "7.5 ips", "15 ips", "30 ips" };
    return kNames[std::clamp(index, 0, 3)];
}

const char* CustomStudioTapePlugin::eqStandardName(int index) {
    return kEqStandards[std::clamp(index, 0, 3)];
}

const char* CustomStudioTapePlugin::oversamplingName(int index) {
    static const char* const kNames[4] { "2x", "4x", "8x", "16x" };
    return kNames[std::clamp(index, 0, 3)];
}

std::string CustomStudioTapePlugin::selectedComponentId(int slot) const {
    if (slot < 0 || slot >= kNumSlots) return {};

    const auto& order = kChainOrder;
    const auto& ids = tape::componentIdsFor(order[static_cast<std::size_t>(slot)]);
    const int index = std::clamp(static_cast<int>(std::lround(target(kChassis + slot))), 0,
                                static_cast<int>(ids.size()) - 1);
    return ids[static_cast<std::size_t>(index)];
}

} // namespace opk::plugins
