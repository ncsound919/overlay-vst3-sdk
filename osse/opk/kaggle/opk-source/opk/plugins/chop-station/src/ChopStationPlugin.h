#pragma once

// Chop Station on OPK.
//
// Ported from the JUCE plugin at `E:\VST PLUGINS\Chop-Station` (Source/
// PluginProcessor + Source/Dsp/ChopEngine.h). Instrument: MIDI notes in, stereo
// sampler audio out. The engine in `chop/ChopEngine.h` is the original DSP
// re-expressed without JUCE; this class is the `opk::Plugin` contract around
// it - parameter atomics, transport, events, meters, scope, state and the UI
// bridge.
//
// Threading: `paramChanged` only stores an atomic target; `process` reads the
// atomics at block start (the original read APVTS once per processBlock).
// `prepare`/`reset` run with audio stopped. State save/load and UI actions run on
// the message thread and take the engine's data mutex, which the audio thread
// only ever try-locks.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "chop/ChopEngine.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class ChopStationPlugin final : public Plugin {
  public:
    // params.json order (codegen emits the same order). Permanent.
    enum Param : int {
        kPitch = 0,
        kFine,
        kGain,
        kPan,
        kReverse,
        kAttack,
        kDecay,
        kSustain,
        kRelease,
        kChoke,
        kFilterType,
        kCutoff,
        kResonance,
        kDrive,
        kBits,
        kStretch,
        kLofi,
        kLofiBits,
        kLofiRate,
        kDelayMix,
        kDelayTime,
        kDelayFb,
        kReverbMix,
        kMasterGain,
        kBpm,
        kSeqPlay,
        kSensitivity,
        kSlices,
        kSwing,
        kNoteRepeat,
        kRepeatRate,
        kChopMode,
        kGridDiv,
        kWarpMode,
        kSrcTempo,
        kScaleType,
        kArpOn,
        kArpMode,
        kArpRate,
        kArpOctaves,
        kArpGate,
        kClockSync,
        kNumParams,
    };

    ChopStationPlugin() noexcept {
        static_assert(opk::generated::kChopStationParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerChopStationParams(params_);
        opk::generated::registerChopStationMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName,
                                      opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId,
                                      true};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }

    // ------------------------------------------------------------ lifecycle
    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        maxBlockSize_ = std::max(1, context.maxBlockSize);
        engine_.prepare(sampleRate_, maxBlockSize_);
        reset();
    }

    void reset() override {
        engine_.reset();
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    // -------------------------------------------------------------- process
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams && std::isfinite(event.value)) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.info(event.param).clamp(
                        params_.denormalise(event.param, event.value)),
                    std::memory_order_relaxed);
            }
        }

        const chopstation::Settings settings = readSettings(context);
        engine_.process(audio.channels, audio.numChannels, audio.numFrames, events, settings);

        // Resampling capture records the finished instrument output (MPC resample).
        if (engine_.isCapturing()) {
            engine_.feedCapture(audio.channels, audio.numChannels, audio.numFrames);
        }

        // Peaks, meters and the scope ring (the original updateUiPeaks).
        float peakL = 0.0f;
        float peakR = 0.0f;
        const int frames = audio.numFrames;
        for (int i = 0; i < frames; ++i) {
            const float l = audio.channels[0] != nullptr ? audio.channels[0][i] : 0.0f;
            const float r = audio.numChannels > 1 && audio.channels[1] != nullptr
                                ? audio.channels[1][i]
                                : l;
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
            scope_.write(l, r);
        }

        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1.0e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1.0e-6f)));
    }

    // --------------------------------------------------------------- params
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams || !std::isfinite(plainValue)) return;
        targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(plainValue),
                                                        std::memory_order_relaxed);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------- state
    // Payload v1:
    //   u32 magic "CS01" | u32 version | u32 count |
    //   count x (u64 stableId, f32 plain) |
    //   u32 stepMask | 16 x f32 stepVelocity |
    //   32 x u8 sliceMuteGroup | u32 markerCount | markerCount x f32 |
    //   32 x f32 sliceDelaySend | 32 x f32 sliceReverbSend |
    //   string samplePath |
    //   4 x (string zonePath, f32 keyLo, keyHi, velLo, velHi, rrGroup, rootNote, gain)
    void saveState(StateWriter& writer) const override {
        engine_.pruneRetired();
        writer.writeU32(kStateMagic);
        writer.writeU32(kStateVersion);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
        }

        writer.writeU32(static_cast<std::uint32_t>(engine_.getStepMask()));
        for (int i = 0; i < chopstation::numSteps; ++i) {
            writer.writeF32(engine_.getStepVelocity(i));
        }
        for (int i = 0; i < chopstation::maxSlices; ++i) {
            writer.writeU8(static_cast<std::uint8_t>(engine_.getSliceMuteGroup(i)));
        }

        const int markers = engine_.getManualMarkerCount();
        writer.writeU32(static_cast<std::uint32_t>(markers));
        for (int i = 0; i < markers; ++i) writer.writeF32(engine_.getManualMarker(i));

        for (int i = 0; i < chopstation::maxSlices; ++i) {
            writer.writeF32(engine_.getSliceDelaySend(i));
            writer.writeF32(engine_.getSliceReverbSend(i));
        }

        writer.writeString(engine_.getLoadedFile());
        for (int z = 0; z < chopstation::maxZones; ++z) {
            writer.writeString(engine_.getZoneFile(z));
            writer.writeF32(static_cast<float>(engine_.getZoneKeyLo(z)));
            writer.writeF32(static_cast<float>(engine_.getZoneKeyHi(z)));
            writer.writeF32(static_cast<float>(engine_.getZoneVelLo(z)));
            writer.writeF32(static_cast<float>(engine_.getZoneVelHi(z)));
            writer.writeF32(static_cast<float>(engine_.getZoneRrGroup(z)));
            writer.writeF32(static_cast<float>(engine_.getZoneRootNote(z)));
            writer.writeF32(engine_.getZoneGain(z));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU32(version) || version == 0 || version > kStateVersion) return false;
        if (!reader.readU32(count) || count > static_cast<std::uint32_t>(opk::kMaxParams)) {
            return false;
        }

        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam && std::isfinite(value)) {
                targets_[static_cast<std::size_t>(index)].store(
                    params_.info(index).clamp(value), std::memory_order_relaxed);
            }
        }

        std::uint32_t stepMask = 0;
        if (!reader.readU32(stepMask)) return false;
        engine_.setStepMask(static_cast<int>(stepMask));
        for (int i = 0; i < chopstation::numSteps; ++i) {
            float velocity = 0.0f;
            if (!reader.readF32(velocity)) return false;
            engine_.setStepVelocity(i, velocity);
        }
        for (int i = 0; i < chopstation::maxSlices; ++i) {
            std::uint8_t group = 0;
            if (!reader.readU8(group)) return false;
            engine_.setSliceMuteGroup(i, group);
        }

        std::uint32_t markers = 0;
        if (!reader.readU32(markers) || markers > static_cast<std::uint32_t>(chopstation::maxSlices)) {
            return false;
        }
        engine_.setManualMarkerCount(static_cast<int>(markers));
        for (std::uint32_t i = 0; i < markers; ++i) {
            float fraction = 0.0f;
            if (!reader.readF32(fraction)) return false;
            engine_.setManualMarker(static_cast<int>(i), fraction);
        }

        for (int i = 0; i < chopstation::maxSlices; ++i) {
            float delay = 0.0f;
            float reverb = 0.0f;
            if (!reader.readF32(delay) || !reader.readF32(reverb)) return false;
            engine_.setSliceDelaySend(i, delay);
            engine_.setSliceReverbSend(i, reverb);
        }

        std::string_view samplePath;
        if (!reader.readString(samplePath)) return false;
        if (!samplePath.empty() && fileExists(std::string(samplePath))) {
            std::string error;
            engine_.loadZone(0, std::string(samplePath), error);
        }

        for (int z = 0; z < chopstation::maxZones; ++z) {
            std::string_view zonePath;
            float keyLo = 0, keyHi = 127, velLo = 1, velHi = 127, rrGroup = 0, rootNote = -1,
                  gain = 1;
            if (!reader.readString(zonePath) || !reader.readF32(keyLo) ||
                !reader.readF32(keyHi) || !reader.readF32(velLo) || !reader.readF32(velHi) ||
                !reader.readF32(rrGroup) || !reader.readF32(rootNote) || !reader.readF32(gain)) {
                return false;
            }
            if (!zonePath.empty() && fileExists(std::string(zonePath))) {
                std::string error;
                engine_.loadZone(z, std::string(zonePath), error);
            }
            if (engine_.isZoneLoaded(z)) {
                engine_.setZoneMapping(z, static_cast<int>(keyLo), static_cast<int>(keyHi),
                                       static_cast<int>(velLo), static_cast<int>(velHi),
                                       static_cast<int>(rrGroup), static_cast<int>(rootNote),
                                       gain);
            }
        }

        // Re-derive the slice map from the restored parameters and markers.
        engine_.reslice(paramValue(kSensitivity), static_cast<int>(paramValue(kSlices)),
                        static_cast<int>(paramValue(kChopMode)),
                        gridCount(static_cast<int>(paramValue(kGridDiv))));
        return true;
    }

    // -------------------------------------------------------------- UI bridge
    std::string uiStateJson() override {
        engine_.pruneRetired();

        const std::uint32_t generation = engine_.getSampleGeneration();
        if (generation != uiCacheGeneration_) {
            uiCacheGeneration_ = generation;
            uiCachePeaks_.clear();
            uiCacheSlices_.clear();

            std::vector<int> starts;
            engine_.getSliceStarts(starts);
            const auto sample = engine_.getSample();
            const int total = sample != nullptr ? sample->getNumSamples() : 0;

            if (total > 0) {
                constexpr int kBuckets = 128;
                uiCachePeaks_.resize(kBuckets);
                float peak = 0.0f;
                for (int b = 0; b < kBuckets; ++b) {
                    const int begin = static_cast<int>(static_cast<std::int64_t>(b) * total / kBuckets);
                    const int end = std::max(begin + 1, static_cast<int>(static_cast<std::int64_t>(b + 1) * total / kBuckets));
                    float local = 0.0f;
                    for (int i = begin; i < end; i += 8) {
                        local = std::max(local, std::fabs(sample->getSample(0, i)));
                    }
                    uiCachePeaks_[static_cast<std::size_t>(b)] = local;
                    peak = std::max(peak, local);
                }
                if (peak > 0.0001f) {
                    for (auto& value : uiCachePeaks_) value = std::clamp(value / peak, 0.0f, 1.0f);
                }
                uiCacheSlices_ = starts;
                uiCacheTotal_ = total;
            } else {
                uiCacheTotal_ = 0;
            }
        }

        std::string out;
        out.reserve(2048);
        out += "{\"sample\":\"";
        appendEscaped(out, chopstation::fileNameOf(engine_.getLoadedFile()));
        out += "\",\"armedZone\":";
        out += std::to_string(armedZone_.load(std::memory_order_relaxed));
        out += ",\"waveform\":[";
        appendFloats(out, uiCachePeaks_);
        out += "],\"slices\":[";
        for (std::size_t i = 0; i < uiCacheSlices_.size(); ++i) {
            if (i != 0) out += ',';
            appendFloat(out, uiCacheTotal_ > 0 ? static_cast<float>(uiCacheSlices_[i]) /
                                                   static_cast<float>(uiCacheTotal_)
                                             : 0.0f);
        }
        out += "],\"steps\":[";
        for (int i = 0; i < chopstation::numSteps; ++i) {
            if (i != 0) out += ',';
            out += engine_.getStep(i) ? '1' : '0';
        }
        out += "],\"markers\":[";
        for (int i = 0; i < engine_.getManualMarkerCount(); ++i) {
            if (i != 0) out += ',';
            appendFloat(out, engine_.getManualMarker(i));
        }
        out += "],\"zones\":[";
        for (int z = 0; z < chopstation::maxZones; ++z) {
            if (z != 0) out += ',';
            out += "{\"loaded\":";
            out += engine_.isZoneLoaded(z) ? "true" : "false";
            out += ",\"name\":\"";
            appendEscaped(out, chopstation::fileNameOf(engine_.getZoneFile(z)));
            out += "\",\"gain\":";
            appendFloat(out, engine_.getZoneGain(z));
            out += ",\"keyLo\":" + std::to_string(engine_.getZoneKeyLo(z));
            out += ",\"keyHi\":" + std::to_string(engine_.getZoneKeyHi(z));
            out += ",\"velLo\":" + std::to_string(engine_.getZoneVelLo(z));
            out += ",\"velHi\":" + std::to_string(engine_.getZoneVelHi(z));
            out += ",\"rrGroup\":" + std::to_string(engine_.getZoneRrGroup(z));
            out += ",\"rootNote\":" + std::to_string(engine_.getZoneRootNote(z));
            out += ",\"hits\":" + std::to_string(engine_.getZoneHits(z));
            out += '}';
        }
        out += "],\"arpCount\":";
        out += std::to_string(engine_.getArpCount());
        out += ",\"repeatCount\":";
        out += std::to_string(engine_.getRepeatCount());
        out += ",\"resampling\":";
        out += engine_.isCapturing() ? "true" : "false";
        out += '}';
        return out;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "loadSample" && !payload.empty()) {
            const int armed = armedZone_.exchange(0);
            std::string error;
            if (armed > 0) engine_.loadZone(armed, std::string(payload), error);
            else engine_.loadFile(std::string(payload), error);
        } else if (actionId == "reslice") {
            resliceFromParams();
        } else if (actionId == "resample.start") {
            engine_.beginCapture();
        } else if (actionId == "resample.finish") {
            finishResample();
        } else if (actionId.rfind("zoneTarget.", 0) == 0) {
            armedZone_.store(std::clamp(std::atoi(std::string(actionId.substr(11)).c_str()), 0,
                                        chopstation::maxZones - 1));
        } else if (actionId.rfind("zoneClear.", 0) == 0) {
            engine_.clearZone(std::clamp(std::atoi(std::string(actionId.substr(10)).c_str()), 0,
                                         chopstation::maxZones - 1));
        } else if (actionId == "marker.add" && !payload.empty()) {
            const int count = engine_.getManualMarkerCount();
            if (count < chopstation::maxSlices) {
                engine_.setManualMarker(count, static_cast<float>(std::atof(std::string(payload).c_str())));
                if (static_cast<int>(paramValue(kChopMode)) == 2) resliceFromParams();
            }
        } else if (actionId == "marker.move") {
            const auto comma = payload.find(',');
            if (comma != std::string_view::npos) {
                const int index = std::atoi(std::string(payload.substr(0, comma)).c_str());
                const float fraction =
                    static_cast<float>(std::atof(std::string(payload.substr(comma + 1)).c_str()));
                if (index >= 0 && index < engine_.getManualMarkerCount()) {
                    engine_.setManualMarker(index, fraction);
                    if (static_cast<int>(paramValue(kChopMode)) == 2) resliceFromParams();
                }
            }
        } else if (actionId == "marker.remove" && !payload.empty()) {
            const int index = std::atoi(std::string(payload).c_str());
            const int count = engine_.getManualMarkerCount();
            if (index >= 0 && index < count) {
                float fractions[chopstation::maxSlices]{};
                for (int i = 0; i < count; ++i) fractions[i] = engine_.getManualMarker(i);
                engine_.setManualMarkerCount(count - 1);
                for (int i = 0; i + 1 < count; ++i) {
                    engine_.setManualMarker(i, fractions[i < index ? i : i + 1]);
                }
                if (static_cast<int>(paramValue(kChopMode)) == 2) resliceFromParams();
            }
        } else if (actionId == "marker.clear") {
            engine_.setManualMarkerCount(0);
            if (static_cast<int>(paramValue(kChopMode)) == 2) resliceFromParams();
        } else if (actionId == "zoneMapping") {
            int values[8]{};
            float gain = 1.0f;
            int count = 0;
            std::string_view rest = payload;
            while (count < 8 && !rest.empty()) {
                const auto comma = rest.find(',');
                const std::string_view token = rest.substr(0, comma);
                if (count == 7) gain = static_cast<float>(std::atof(std::string(token).c_str()));
                else values[count] = std::atoi(std::string(token).c_str());
                ++count;
                if (comma == std::string_view::npos) break;
                rest = rest.substr(comma + 1);
            }
            if (count == 8) {
                engine_.setZoneMapping(values[0], values[1], values[2], values[3], values[4],
                                       values[5], values[6], gain);
            }
        }
        return uiStateJson();
    }

    // ------------------------------------------------- message-thread helpers
    // The original Processor's console API, kept for the surface actions and
    // the tests: the web console drove these through `setExtra`.
    bool loadSample(const std::string& path, std::string& error) {
        return engine_.loadFile(path, error);
    }

    bool loadLayerSample(int zone, const std::string& path, std::string& error) {
        return engine_.loadZone(zone, path, error);
    }

    void resliceNow(float sensitivity, int slices, int mode = 0, int gridDivisions = 8) {
        engine_.reslice(sensitivity, slices, mode, gridDivisions);
    }

    void resliceFromParams() {
        engine_.reslice(paramValue(kSensitivity), static_cast<int>(paramValue(kSlices)),
                        static_cast<int>(paramValue(kChopMode)),
                        gridCount(static_cast<int>(paramValue(kGridDiv))));
    }

    void startResample() { engine_.beginCapture(); }
    bool isResampling() const { return engine_.isCapturing(); }

    bool finishResample() {
        return engine_.finishCapture(paramValue(kSensitivity), static_cast<int>(paramValue(kSlices)),
                                     static_cast<int>(paramValue(kChopMode)),
                                     gridCount(static_cast<int>(paramValue(kGridDiv))));
    }

    // Test/insight access to the ported engine (message thread while stopped).
    chopstation::Engine& engine() noexcept { return engine_; }
    const chopstation::Engine& engine() const noexcept { return engine_; }

  private:
    static constexpr std::uint32_t kStateMagic = 0x31305343u; // "CS01"
    static constexpr std::uint32_t kStateVersion = 1;

    float value(Param p) const noexcept {
        return targets_[static_cast<std::size_t>(p)].load(std::memory_order_relaxed);
    }

    static int gridCount(int index) noexcept {
        static constexpr int kGridCounts[] = {2, 4, 8, 16, 32};
        return kGridCounts[std::clamp(index, 0, 4)];
    }

    static float rateForRepeat(int index) noexcept {
        static constexpr float kRates[] = {1.0f, 2.0f, 4.0f, 8.0f};
        return kRates[std::clamp(index, 0, 3)];
    }

    chopstation::Settings readSettings(const ProcessContext& context) const noexcept {
        chopstation::Settings s;
        s.pitch = value(kPitch);
        s.fine = value(kFine);
        s.gain = value(kGain);
        s.pan = value(kPan);
        s.reverse = value(kReverse) > 0.5f;
        s.attack = value(kAttack);
        s.decay = value(kDecay);
        s.sustain = value(kSustain);
        s.release = value(kRelease);
        s.choke = static_cast<int>(value(kChoke));
        s.filterType = static_cast<int>(value(kFilterType));
        s.cutoff = value(kCutoff);
        s.resonance = value(kResonance);
        s.drive = value(kDrive);
        s.bits = value(kBits);
        s.stretch = value(kStretch);
        s.lofi = value(kLofi) > 0.5f;
        s.lofiBits = value(kLofiBits);
        s.lofiRate = static_cast<int>(value(kLofiRate));
        s.delayMix = value(kDelayMix);
        s.delayTime = value(kDelayTime);
        s.delayFb = value(kDelayFb);
        s.reverbMix = value(kReverbMix);
        s.masterGain = value(kMasterGain);
        s.bpm = value(kBpm);
        s.seqPlaying = value(kSeqPlay) > 0.5f;
        s.swing = value(kSwing);
        s.noteRepeat = value(kNoteRepeat) > 0.5f;
        s.repeatRate = rateForRepeat(static_cast<int>(value(kRepeatRate)));
        s.chopMode = static_cast<int>(value(kChopMode));
        s.gridDivisions = gridCount(static_cast<int>(value(kGridDiv)));
        s.warpMode = static_cast<int>(value(kWarpMode));
        s.srcTempo = value(kSrcTempo);
        s.scaleType = static_cast<int>(value(kScaleType));
        s.arpOn = value(kArpOn) > 0.5f;
        s.arpMode = static_cast<int>(value(kArpMode));
        s.arpRate = rateForRepeat(static_cast<int>(value(kArpRate)));
        s.arpOctaves = static_cast<int>(value(kArpOctaves));
        s.arpGate = value(kArpGate);
        s.syncToHost = value(kClockSync) > 0.5f;

        s.hostBpm = static_cast<float>(context.transport.bpm);
        s.ppq = context.transport.ppqPosition;
        s.hostPlaying = context.transport.playing;
        return s;
    }

    static bool fileExists(const std::string& path) {
        if (path.empty()) return false;
        std::ifstream file(path, std::ios::binary);
        return file.good();
    }

    static void appendEscaped(std::string& out, const std::string& text) {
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
    }

    static void appendFloat(std::string& out, float value) {
        char number[32];
        std::snprintf(number, sizeof(number), "%.4f", static_cast<double>(value));
        out += number;
    }

    static void appendFloats(std::string& out, const std::vector<float>& values) {
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (i != 0) out += ',';
            appendFloat(out, values[i]);
        }
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    std::array<std::atomic<float>, kNumParams> targets_{};
    chopstation::Engine engine_;
    std::atomic<int> armedZone_{0};

    // uiStateJson cache (message thread only).
    std::uint32_t uiCacheGeneration_ = 0xFFFFFFFFu;
    std::vector<float> uiCachePeaks_;
    std::vector<int> uiCacheSlices_;
    int uiCacheTotal_ = 0;

    double sampleRate_ = kDefaultSampleRate;
    int maxBlockSize_ = kDefaultBlockSize;
};

} // namespace opk::plugins
