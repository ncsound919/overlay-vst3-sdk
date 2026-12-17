#pragma once

// DrumO - an old-school 16-pad drum machine / rompler on OPK.
//
// 24 factory kits from the embedded sample bank, a 32-voice one-shot pool with
// hat choke, per-pad level/tune/decay/pan/mute, and a 16-step sequencer that
// locks to the host transport (or free-runs on the Tempo parameter).

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "drumo/BreakGenerator.h"
#include "drumo/DrumEngine.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class DrumoPlugin final : public Plugin {
  public:
    static constexpr int kNumParams = static_cast<int>(opk::generated::kDrumoParams.size());
    static constexpr int kPadCount = drumo::kNumPads;

    DrumoPlugin() noexcept {
        opk::generated::registerDrumoParams(params_);
        opk::generated::registerDrumoMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        meterVoices_ = meters_.find("voices");
        meterStep_ = meters_.find("seq.step");
        meterClock_ = meters_.find("seq.clock");
        meterGr_ = meters_.find("fx.gr");

        route_.fill(kRouteNone);
        const auto bind = [this](const std::string& id, int route) {
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam && index < kNumParams) {
                route_[static_cast<std::size_t>(index)] = static_cast<std::int16_t>(route);
            }
        };
        bind("kit", kRouteKit);
        bind("master", kRouteMaster);
        bind("bpm", kRouteBpm);
        bind("swing", kRouteSwing);
        bind("length", kRouteLength);
        bind("humanize", kRouteHumanize);
        bind("fx.drive", kRouteFxDrive);
        bind("fx.crush", kRouteFxCrush);
        bind("fx.downsample", kRouteFxDown);
        bind("fx.tone", kRouteFxTone);
        bind("fx.lowcut", kRouteFxLowCut);
        bind("fx.drive.mode", kRouteFxMode);
        bind("fx.wobble", kRouteFxWobble);
        bind("fx.wobble.rate", kRouteFxWobbleRate);
        bind("fx.noise", kRouteFxNoise);
        bind("fx.comp", kRouteFxComp);
        bind("fx.bypass", kRouteFxBypass);
        bind("pre.on", kRoutePreOn);
        bind("pre.model", kRoutePreModel);
        bind("pre.drive", kRoutePreDrive);
        bind("pre.out", kRoutePreOut);
        bind("sum.on", kRouteSumOn);
        bind("sum.drive", kRouteSumDrive);
        bind("sum.noise", kRouteSumNoise);
        for (int pad = 0; pad < drumo::kNumTotalPads; ++pad) {
            bind(padParamId(pad, "level"), kRoutePadBase + pad * 8 + drumo::kPadLevel);
            bind(padParamId(pad, "tune"), kRoutePadBase + pad * 8 + drumo::kPadTune);
            bind(padParamId(pad, "decay"), kRoutePadBase + pad * 8 + drumo::kPadDecay);
            bind(padParamId(pad, "pan"), kRoutePadBase + pad * 8 + drumo::kPadPan);
            bind(padParamId(pad, "mute"), kRoutePadBase + pad * 8 + drumo::kPadMute);
        }
        // Sound-design layer: 8 controls on each of the 16 drum pads.
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            bind(padParamId(pad, "synth"), kRouteDesignBase + pad * 8 + drumo::kDesignSynth);
            bind(padParamId(pad, "body"), kRouteDesignBase + pad * 8 + drumo::kDesignBody);
            bind(padParamId(pad, "noise"), kRouteDesignBase + pad * 8 + drumo::kDesignNoise);
            bind(padParamId(pad, "metal"), kRouteDesignBase + pad * 8 + drumo::kDesignMetal);
            bind(padParamId(pad, "pitch"), kRouteDesignBase + pad * 8 + drumo::kDesignPitch);
            bind(padParamId(pad, "penv"), kRouteDesignBase + pad * 8 + drumo::kDesignPitchEnv);
            bind(padParamId(pad, "filter"), kRouteDesignBase + pad * 8 + drumo::kDesignFilter);
            bind(padParamId(pad, "drive"), kRouteDesignBase + pad * 8 + drumo::kDesignDrive);
        }

        for (int i = 0; i < kNumParams; ++i) {
            const float value = params_.info(i).defaultValue;
            targets_[static_cast<std::size_t>(i)].store(value, std::memory_order_relaxed);
            applyRoute(route_[static_cast<std::size_t>(i)], value);
        }
    }

    // ------------------------------------------------------------- identity --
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

    // Exposed for the editor-independent pieces (tests, future hosts): the
    // pattern and free-run transport are plugin state, not host parameters.
    drumo::PatternStore& pattern() noexcept { return engine_.pattern(); }
    const drumo::PatternStore& pattern() const noexcept { return engine_.pattern(); }
    void setTransport(bool playing) noexcept { engine_.setTransport(playing); }
    bool transport() const noexcept { return engine_.transport(); }

    // ------------------------------------------------------------- lifecycle --
    void prepare(const PrepareContext& context) override {
        engine_.prepare(context.sampleRate, context.maxBlockSize);
        // Host rate may have changed: republish user samples resampled to it.
        if (hasUserContent()) publishUserBank();
        scope_.clear();
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
    }

    bool hasUserContent() const noexcept {
        for (const auto& pcm : userPcm_) {
            if (!pcm.empty()) return true;
        }
        return false;
    }

    // Bytes of user PCM that will travel embedded in the state (same greedy
    // budget as saveState).
    std::size_t embeddedSampleBytes() const noexcept {
        std::size_t total = 0;
        for (const auto& pcm : userPcm_) {
            const std::size_t bytes = pcm.size() * sizeof(std::int16_t);
            if (bytes == 0 || total + bytes > kMaxEmbedBytes) continue;
            total += bytes;
        }
        return total;
    }

    // The mic preamp's oversampler is always in the path (dry bypass ring when
    // off), so the reported latency never changes with pre.on.
    int latencySamples() const override { return engine_.latencySamples(); }

    void reset() override {
        engine_.reset();
        scope_.clear();
    }

    // ---------------------------------------------------------------- process --
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid() || audio.channels[0] == nullptr) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                const float plain = params_.denormalise(event.param, event.value);
                targets_[static_cast<std::size_t>(event.param)].store(
                    plain, std::memory_order_relaxed);
                applyRoute(route_[static_cast<std::size_t>(event.param)], plain);
            }
        }

        engine_.process(context, audio, events);

        float peakL = 0.0f;
        float peakR = 0.0f;
        const int frames = audio.numFrames;
        for (int i = 0; i < frames; ++i) {
            const float l = audio.channels[0][i];
            const float r = audio.numChannels > 1 ? audio.channels[1][i] : l;
            scope_.write(l, r);
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
        }

        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1.0e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1.0e-6f)));
        meters_.setValue(meterVoices_, static_cast<float>(engine_.activeVoices()));
        meters_.setValue(meterStep_, static_cast<float>(engine_.lastStep()));
        meters_.setValue(meterClock_, engine_.clockRunning() ? 1.0f : 0.0f);
        meters_.setValue(meterGr_, engine_.gainReductionDb());
    }

    // ------------------------------------------------------------ host bridge --
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue, std::memory_order_relaxed);
        applyRoute(route_[static_cast<std::size_t>(index)], plainValue);
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // Loads (or clears) the user sample folder. Message thread only; the bank
    // is installed by the audio thread at an idle moment (see DrumEngine).
    void setUserFolder(const std::string& folder) {
        engine_.drainUserBanks();
        if (loadDrumSlots(folder)) {
            userFolder_ = folder;
            publishUserBank();
        }
    }

    // Points the FX slots at a folder: the first 8 WAVs fill the FX pads.
    void setFxFolder(const std::string& folder) {
        engine_.drainUserBanks();
        if (loadFxSlots(folder)) {
            userFxFolder_ = folder;
            publishUserBank();
        }
    }

    // Fills the drum slots from a folder (empty = clear). Returns false when
    // the folder has no usable WAV; the slots are then left untouched.
    bool loadDrumSlots(const std::string& folder) {
        if (folder.empty()) {
            clearSlots(0, drumo::kNumPads);
            userDrumNames_.fill(std::string());
            return true;
        }
        std::string error;
        auto loaded = drumo::loadUserFolder(folder, &error);
        if (!loaded) {
            userFolderError_ = error;
            return false;
        }
        clearSlots(0, drumo::kNumPads);
        userDrumNames_.fill(std::string());
        for (int slot = 0; slot < drumo::kNumPads; ++slot) {
            const auto index = static_cast<std::size_t>(slot);
            if (!loaded->views[index].valid()) continue;
            userPcm_[index] = std::move(loaded->pcm[index]);
            userRates_[index] = loaded->views[index].sampleRate;
            userDrumNames_[index] = loaded->names[index];
        }
        return true;
    }

    // Same for the 8 FX slots.
    bool loadFxSlots(const std::string& folder) {
        if (folder.empty()) {
            clearFxSlots();
            return true;
        }
        std::string error;
        const auto files = drumo::listWavFolder(folder, &error);
        if (files.empty()) {
            userFolderError_ = error.empty() ? "no WAV files" : error;
            return false;
        }
        std::array<std::vector<std::int16_t>, drumo::bank::kNumFxPads> pcm;
        std::array<float, drumo::bank::kNumFxPads> rates{};
        std::array<std::string, drumo::bank::kNumFxPads> names;
        int loaded = 0;
        for (std::size_t i = 0;
             i < files.size() && i < static_cast<std::size_t>(drumo::bank::kNumFxPads); ++i) {
            drumo::LoadedWav wav;
            if (!drumo::loadWavMono16(files[i], wav)) continue;
            pcm[i] = std::move(wav.pcm);
            rates[i] = wav.sampleRate;
            names[i] = drumo::pathToUtf8(files[i].filename());
            loaded += 1;
        }
        if (loaded == 0) {
            userFolderError_ = "no playable WAV files";
            return false;
        }
        clearFxSlots();
        for (int slot = 0; slot < drumo::bank::kNumFxPads; ++slot) {
            const auto index = static_cast<std::size_t>(drumo::kFxSlotBase + slot);
            userPcm_[index] = std::move(pcm[static_cast<std::size_t>(slot)]);
            userRates_[index] = rates[static_cast<std::size_t>(slot)];
            userFxNames_[static_cast<std::size_t>(slot)] = names[static_cast<std::size_t>(slot)];
        }
        return true;
    }

    // Loads one file into an FX slot (per-slot browsing) and remembers its
    // folder for the next browse.
    void pickFxSlot(int slot, const std::string& path) {
        if (slot < 0 || slot >= drumo::bank::kNumFxPads) return;
        drumo::LoadedWav wav;
        if (!drumo::loadWavMono16(drumo::pathFromUtf8(path), wav)) {
            userFolderError_ = "cannot read WAV file";
            return;
        }
        engine_.drainUserBanks();
        const auto index = static_cast<std::size_t>(drumo::kFxSlotBase + slot);
        userPcm_[index] = std::move(wav.pcm);
        userRates_[index] = wav.sampleRate;
        userFxNames_[static_cast<std::size_t>(slot)] =
            drumo::pathToUtf8(drumo::pathFromUtf8(path).filename());
        userFxFolder_ = drumo::pathToUtf8(drumo::pathFromUtf8(path).parent_path());
        publishUserBank();
    }

    void clearFxSlot(int slot) {
        if (slot < 0 || slot >= drumo::bank::kNumFxPads) return;
        const auto index = static_cast<std::size_t>(drumo::kFxSlotBase + slot);
        userPcm_[index].clear();
        userRates_[index] = 0.0f;
        userFxNames_[static_cast<std::size_t>(slot)].clear();
        publishUserBank();
    }

    // Builds a fresh immutable bank from the master slots and schedules it.
    // Source PCM is stored at its file rate; this is where it is band-limited
    // resampled to the host rate, so playback runs at rate 1 (no aliasing on
    // high-rate one-shots) and host-rate changes are handled in prepare().
    void publishUserBank() {
        engine_.drainUserBanks();
        auto bank = std::make_unique<drumo::UserSampleBank>();
        const double hostRate = engine_.hostSampleRate();
        for (int slot = 0; slot < drumo::kNumUserPads; ++slot) {
            const auto index = static_cast<std::size_t>(slot);
            if (userPcm_[index].empty()) continue;
            std::vector<std::int16_t> pcm =
                drumo::resamplePcm(userPcm_[index], userRates_[index], hostRate);
            if (pcm.empty()) continue;
            bank->pcm[index] = std::move(pcm);
            bank->views[index] = {bank->pcm[index].data(),
                                  static_cast<std::uint32_t>(bank->pcm[index].size()),
                                  static_cast<float>(hostRate), 0.0f};
            bank->names[index] = slot < drumo::kNumPads
                                     ? userDrumNames_[static_cast<std::size_t>(slot)]
                                     : userFxNames_[static_cast<std::size_t>(slot - drumo::kFxSlotBase)];
            bank->loadedPads += 1;
        }
        if (engine_.scheduleUserBank(std::move(bank))) {
            userFolderError_.clear();
        } else {
            userFolderError_ = "busy"; // the previous bank is still waiting for silence
        }
    }

    void clearSlots(int first, int count) {
        for (int slot = first; slot < first + count; ++slot) {
            const auto index = static_cast<std::size_t>(slot);
            userPcm_[index].clear();
            userRates_[index] = 0.0f;
        }
    }

    void clearFxSlots() {
        clearSlots(drumo::kFxSlotBase, drumo::bank::kNumFxPads);
        for (auto& name : userFxNames_) name.clear();
    }

    // -------------------------------------------------------------------- state --
    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagic);
        writer.writeU16(kStateVersion);
        writer.writeU16(0);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            writer.writeU64(engine_.pattern().stepBits(step));
        }
        writer.writeU8(engine_.transport() ? 1 : 0);
        writer.writeU32(engine_.pattern().accents());
        // v4: the user sample folder (UTF-8). Empty = factory bank only.
        // v5: followed by the FX browse folder.
        writer.writeU32(static_cast<std::uint32_t>(userFolder_.size()));
        for (const char c : userFolder_) writer.writeU8(static_cast<std::uint8_t>(c));
        writer.writeU32(static_cast<std::uint32_t>(userFxFolder_.size()));
        for (const char c : userFxFolder_) writer.writeU8(static_cast<std::uint8_t>(c));
        // v6: per-channel feel (swing 0..1, nudge ms) for the 16 drum pads.
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            writer.writeF32(engine_.padSwing(pad));
            writer.writeF32(engine_.padNudgeMs(pad));
        }
        // v7: embedded user samples (slot, frames, rate, name, mono PCM). Slots
        // past the budget are not embedded; the folder path still restores them.
        std::vector<int> embedSlots;
        std::size_t budget = 0;
        for (int slot = 0; slot < drumo::kNumUserPads; ++slot) {
            const std::size_t bytes =
                userPcm_[static_cast<std::size_t>(slot)].size() * sizeof(std::int16_t);
            if (bytes == 0 || budget + bytes > kMaxEmbedBytes) continue;
            budget += bytes;
            embedSlots.push_back(slot);
        }
        writer.writeU16(static_cast<std::uint16_t>(embedSlots.size()));
        for (const int slot : embedSlots) {
            const auto index = static_cast<std::size_t>(slot);
            writer.writeU8(static_cast<std::uint8_t>(slot));
            writer.writeU32(static_cast<std::uint32_t>(userPcm_[index].size()));
            writer.writeF32(userRates_[index]);
            const std::string& name =
                slot < drumo::kNumPads
                    ? userDrumNames_[index]
                    : userFxNames_[static_cast<std::size_t>(slot - drumo::kFxSlotBase)];
            const std::size_t nameLen = std::min<std::size_t>(name.size(), 255u);
            writer.writeU16(static_cast<std::uint16_t>(nameLen));
            for (std::size_t i = 0; i < nameLen; ++i) {
                writer.writeU8(static_cast<std::uint8_t>(name[i]));
            }
            writer.writeBytes(userPcm_[index].data(), userPcm_[index].size() * sizeof(std::int16_t));
        }
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t magic = 0;
        std::uint16_t version = 0;
        std::uint16_t reserved = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU16(version) || version < 1 || version > kStateVersion) return false;
        if (!reader.readU16(reserved)) return false;
        if (!reader.readU32(count)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam && index < kNumParams) {
                const float plain = params_.denormalise(index, normalised);
                targets_[static_cast<std::size_t>(index)].store(plain, std::memory_order_relaxed);
                applyRoute(route_[static_cast<std::size_t>(index)], plain);
            }
        }
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            if (version >= 3) {
                std::uint64_t bits = 0;
                if (!reader.readU64(bits)) return false;
                engine_.pattern().setStepBits(step, bits);
            } else {
                std::uint16_t mask = 0;
                if (!reader.readU16(mask)) return false;
                engine_.pattern().setStep(step, mask);
            }
        }
        std::uint8_t playing = 0;
        if (!reader.readU8(playing)) return false;
        engine_.setTransport(playing != 0);
        if (version >= 2) {
            std::uint32_t accents = 0;
            if (!reader.readU32(accents)) return false;
            engine_.pattern().setAccents(accents);
        } else {
            engine_.pattern().setAccents(0);
        }
        std::string drumFolder;
        std::string fxFolder;
        if (version >= 4) {
            if (!readString(reader, drumFolder)) return false;
        }
        if (version >= 5) {
            if (!readString(reader, fxFolder)) return false;
        }
        if (version >= 6) {
            for (int pad = 0; pad < drumo::kNumPads; ++pad) {
                float swing = 0.0f;
                float nudge = 0.0f;
                if (!reader.readF32(swing) || !reader.readF32(nudge)) return false;
                engine_.setPadSwing(pad, swing);
                engine_.setPadNudgeMs(pad, nudge);
            }
        } else {
            for (int pad = 0; pad < drumo::kNumPads; ++pad) {
                engine_.setPadSwing(pad, 0.0f);
                engine_.setPadNudgeMs(pad, 0.0f);
            }
        }
        // v7: embedded user samples. Read them into locals first: slots without
        // an embedded copy fall back to the saved folders below.
        std::array<std::vector<std::int16_t>, drumo::kNumUserPads> embeddedPcm;
        std::array<float, drumo::kNumUserPads> embeddedRates{};
        std::array<std::string, drumo::kNumUserPads> embeddedNames;
        int embeddedDrum = 0;
        int embeddedFx = 0;
        if (version >= 7) {
            std::uint16_t embeddedCount = 0;
            if (!reader.readU16(embeddedCount)) return false;
            if (embeddedCount > drumo::kNumUserPads) return false;
            std::size_t total = 0;
            for (std::uint16_t n = 0; n < embeddedCount; ++n) {
                std::uint8_t slotByte = 0;
                std::uint32_t frames = 0;
                float rate = 0.0f;
                std::uint16_t nameLen = 0;
                if (!reader.readU8(slotByte) || !reader.readU32(frames) ||
                    !reader.readF32(rate) || !reader.readU16(nameLen)) {
                    return false;
                }
                if (slotByte >= drumo::kNumUserPads || nameLen > 255u || !(rate > 0.0f)) {
                    return false;
                }
                std::string name;
                for (std::uint16_t i = 0; i < nameLen; ++i) {
                    std::uint8_t byte = 0;
                    if (!reader.readU8(byte)) return false;
                    name.push_back(static_cast<char>(byte));
                }
                const std::size_t bytes = static_cast<std::size_t>(frames) * sizeof(std::int16_t);
                if (bytes > kMaxEmbedBytes || total + bytes > kMaxEmbedBytes) return false;
                auto& pcm = embeddedPcm[slotByte];
                pcm.resize(frames);
                if (bytes > 0 && !reader.readBytes(pcm.data(), bytes)) return false;
                total += bytes;
                embeddedRates[slotByte] = rate;
                embeddedNames[slotByte] = std::move(name);
                if (slotByte < drumo::kNumPads) {
                    ++embeddedDrum;
                } else {
                    ++embeddedFx;
                }
            }
        }
        undoCount_ = 0;
        redoCount_ = 0;
        lastCoalesceKey_ = 0;
        clearSlots(0, drumo::kNumUserPads);
        userDrumNames_.fill(std::string());
        for (auto& name : userFxNames_) name.clear();
        for (int slot = 0; slot < drumo::kNumUserPads; ++slot) {
            const auto index = static_cast<std::size_t>(slot);
            if (embeddedPcm[index].empty()) continue;
            userPcm_[index] = std::move(embeddedPcm[index]);
            userRates_[index] = embeddedRates[index];
            if (slot < drumo::kNumPads) {
                userDrumNames_[index] = embeddedNames[index];
            } else {
                userFxNames_[static_cast<std::size_t>(slot - drumo::kFxSlotBase)] =
                    embeddedNames[index];
            }
        }
        // Older states (or slots beyond the embed budget) load from the folders.
        if (embeddedDrum == 0 && !drumFolder.empty()) loadDrumSlots(drumFolder);
        if (embeddedFx == 0 && !fxFolder.empty()) loadFxSlots(fxFolder);
        userFolder_ = drumFolder;
        userFxFolder_ = fxFolder;
        publishUserBank();
        return true;
    }

    // --------------------------------------------------------------------- UI --
    std::string uiStateJson() override {
        const drumo::bank::KitInfo& kit = engine_.kitInfo();
        std::string json;
        json.reserve(1600);
        json += "{\"kit\":";
        appendInt(json, engine_.kit());
        json += ",\"kitName\":\"";
        appendEscaped(json, kit.name);
        json += "\",\"kitLabel\":\"";
        appendEscaped(json, kit.label);
        json += "\",\"playing\":";
        json += engine_.transport() ? "true" : "false";
        json += ",\"sampleFolder\":\"";
        appendEscaped(json, userFolder_);
        json += "\",\"sampleError\":\"";
        appendEscaped(json, userFolderError_);
        json += "\",\"userPads\":";
        appendInt(json, engine_.userBank() != nullptr ? engine_.userBank()->loadedPads : 0);
        json += ",\"canUndo\":";
        json += undoCount_ > 0 ? "true" : "false";
        json += ",\"canRedo\":";
        json += redoCount_ > 0 ? "true" : "false";
        json += ",\"preset\":";
        appendInt(json, currentPreset_);
        json += ",\"presets\":[";
        for (int i = 0; i < kNumFactoryPresets; ++i) {
            if (i > 0) json += ',';
            json += '"';
            json += kFactoryPresets[i].name;
            json += '"';
        }
        json += ']';
        json += ",\"embeddedBytes\":";
        appendInt(json, static_cast<int>(embeddedSampleBytes()));
        json += ",\"length\":";
        appendInt(json, engine_.length());
        const drumo::UserSampleBank* user = engine_.userBank();
        json += ",\"pads\":[";
        for (int pad = 0; pad < kPadCount; ++pad) {
            if (pad > 0) json += ',';
            const bool hasUser =
                user != nullptr && user->views[static_cast<std::size_t>(pad)].valid();
            const std::string& userName = userDrumNames_[static_cast<std::size_t>(pad)];
            const std::string_view label = hasUser && !userName.empty()
                                               ? std::string_view(userName)
                                               : std::string_view(kit.pads[pad].label);
            json += "{\"label\":\"";
            appendEscaped(json, label);
            json += "\",\"role\":\"";
            appendEscaped(json, kit.pads[pad].role);
            json += "\",\"note\":";
            appendInt(json, drumo::kPadNotes[pad]);
            json += ",\"hz\":";
            appendFloat(json, hasUser ? 0.0f : engine_.bank().sample(kit.pads[pad].sample).detectedHz, 2);
            json += ",\"user\":";
            json += hasUser ? "true" : "false";
            json += ",\"swing\":";
            appendFloat(json, engine_.padSwing(pad), 3);
            json += ",\"nudge\":";
            appendFloat(json, engine_.padNudgeMs(pad), 1);
            json += '}';
        }
        json += "],\"pattern\":[";
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            if (step > 0) json += ',';
            json += '[';
            for (int pad = 0; pad < drumo::kNumPads; ++pad) {
                if (pad > 0) json += ',';
                appendInt(json, engine_.pattern().velocity(pad, step));
            }
            json += ']';
        }
        json += "],\"accents\":";
        appendInt(json, static_cast<int>(engine_.pattern().accents()));
        json += ",\"fxRoot\":\"";
        appendEscaped(json, userFxFolder_);
        json += "\",\"fxPads\":[";
        for (int pad = 0; pad < drumo::kNumFxPads; ++pad) {
            if (pad > 0) json += ',';
            const drumo::bank::PadInfo& info = drumo::bank::kFxPads[pad];
            const bool hasUser =
                user != nullptr && user->views[drumo::kFxSlotBase + pad].valid();
            const std::string& userName = userFxNames_[static_cast<std::size_t>(pad)];
            json += "{\"label\":\"";
            appendEscaped(json, hasUser && !userName.empty() ? std::string_view(userName)
                                                             : std::string_view(info.label));
            json += "\",\"role\":\"";
            appendEscaped(json, info.role);
            json += "\",\"note\":";
            appendInt(json, drumo::kFxPadNotes[pad]);
            json += ",\"hz\":";
            appendFloat(json, engine_.bank().sample(info.sample).detectedHz, 2);
            json += ",\"user\":";
            json += hasUser ? "true" : "false";
            json += '}';
        }
        json += "]}";
        return json;
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId == "pattern.toggle") {
            int pad = -1;
            int step = -1;
            if (parsePair(payload, pad, step)) {
                pushUndo();
                engine_.pattern().toggle(pad, step);
            }
            return uiStateJson();
        }
        if (actionId == "pattern.cycle") {
            int pad = -1;
            int step = -1;
            if (parsePair(payload, pad, step)) {
                pushUndo();
                engine_.pattern().cycleVelocity(pad, step);
            }
            return uiStateJson();
        }
        if (actionId == "pattern.shift.left") {
            pushUndo();
            engine_.pattern().shiftLeft();
            return uiStateJson();
        }
        if (actionId == "pattern.shift.right") {
            pushUndo();
            engine_.pattern().shiftRight();
            return uiStateJson();
        }
        if (actionId == "pattern.reverse") {
            pushUndo();
            engine_.pattern().reverse();
            return uiStateJson();
        }
        if (actionId == "pattern.euclid") {
            int pad = -1;
            int pulses = 8;
            if (parsePair(payload, pad, pulses)) {
                pushUndo();
                engine_.pattern().euclid(pad, pulses);
            }
            return uiStateJson();
        }
        if (actionId == "tune.toKey") {
            int root = -1;
            const auto result =
                std::from_chars(payload.data(), payload.data() + payload.size(), root);
            if (result.ec == std::errc{}) tuneToKey(root);
            return uiStateJson();
        }
        if (actionId == "pattern.accent") {
            int step = -1;
            const auto result = std::from_chars(payload.data(), payload.data() + payload.size(), step);
            if (result.ec == std::errc{}) {
                pushUndo();
                engine_.pattern().toggleAccent(step);
            }
            return uiStateJson();
        }
        if (actionId == "pattern.clear") {
            pushUndo();
            engine_.pattern().clear();
            return uiStateJson();
        }
        if (actionId == "pattern.demo") {
            pushUndo();
            fillDemoPattern();
            return uiStateJson();
        }
        if (actionId == "pad.swing" || actionId == "pad.nudge") {
            int pad = -1;
            float value = 0.0f;
            if (parsePairFloat(payload, pad, value)) {
                // One undo entry per slider drag (consecutive changes of the
                // same pad+control coalesce).
                const bool swing = actionId == "pad.swing";
                pushUndo((swing ? 0x1000 : 0x2000) + pad);
                if (swing) {
                    engine_.setPadSwing(pad, value);
                } else {
                    engine_.setPadNudgeMs(pad, value);
                }
            }
            return uiStateJson();
        }
        if (actionId == "pattern.break") {
            // Payload: "style,intensity,seed". An invalid payload is ignored.
            std::string_view text = payload;
            const std::size_t first = text.find(',');
            const std::size_t second = first == std::string_view::npos
                                           ? std::string_view::npos
                                           : text.find(',', first + 1);
            if (first != std::string_view::npos && second != std::string_view::npos) {
                const auto head = text.substr(0, first);
                const auto middle = text.substr(first + 1, second - first - 1);
                const auto tail = text.substr(second + 1);
                int style = 0;
                float intensity = 0.6f;
                unsigned int seed = 1;
                const auto r1 = std::from_chars(head.data(), head.data() + head.size(), style);
                const auto r2 =
                    std::from_chars(middle.data(), middle.data() + middle.size(), intensity);
                const auto r3 = std::from_chars(tail.data(), tail.data() + tail.size(), seed);
                if (r1.ec == std::errc{} && r2.ec == std::errc{} && r3.ec == std::errc{}) {
                    pushUndo();
                    drumo::BreakParams breakParams;
                    breakParams.style = style;
                    breakParams.intensity = intensity;
                    breakParams.seed = seed;
                    generateBreakForKit(breakParams);
                }
            }
            return uiStateJson();
        }
        if (actionId == "undo") {
            if (undoCount_ > 0) {
                if (redoCount_ < static_cast<int>(redoStack_.size())) {
                    redoStack_[static_cast<std::size_t>(redoCount_++)] = capturePattern();
                }
                restorePattern(undoStack_[static_cast<std::size_t>(--undoCount_)]);
            }
            lastCoalesceKey_ = 0;
            return uiStateJson();
        }
        if (actionId == "redo") {
            if (redoCount_ > 0) {
                if (undoCount_ < static_cast<int>(undoStack_.size())) {
                    undoStack_[static_cast<std::size_t>(undoCount_++)] = capturePattern();
                }
                restorePattern(redoStack_[static_cast<std::size_t>(--redoCount_)]);
            }
            lastCoalesceKey_ = 0;
            return uiStateJson();
        }
        if (actionId == "preset.factory") {
            int index = -1;
            const auto result =
                std::from_chars(payload.data(), payload.data() + payload.size(), index);
            if (result.ec == std::errc{}) applyFactoryPreset(index);
            return uiStateJson();
        }
        if (actionId == "transport.toggle") {
            engine_.setTransport(!engine_.transport());
            return uiStateJson();
        }
        if (actionId == "transport.stop") {
            engine_.setTransport(false);
            return uiStateJson();
        }
        if (actionId == "samples.folder") {
            setUserFolder(std::string(payload));
            return uiStateJson();
        }
        if (actionId == "samples.clear") {
            setUserFolder(std::string());
            return uiStateJson();
        }
        if (actionId == "fx.folder") {
            setFxFolder(std::string(payload));
            return uiStateJson();
        }
        if (actionId == "fx.clear") {
            clearFxSlots();
            publishUserBank();
            return uiStateJson();
        }
        if (actionId.starts_with("fx.pick.") || actionId.starts_with("fx.clear.")) {
            const bool pick = actionId.starts_with("fx.pick.");
            const std::string_view number = actionId.substr(pick ? 8 : 9);
            int slot = -1;
            const auto result = std::from_chars(number.data(), number.data() + number.size(), slot);
            if (result.ec == std::errc{}) {
                if (pick) {
                    pickFxSlot(slot, std::string(payload));
                } else {
                    clearFxSlot(slot);
                }
            }
            return uiStateJson();
        }
        if (actionId == "ui.refresh") return uiStateJson();
        return {};
    }

  private:
    enum Route : int {
        kRouteNone = -1,
        kRouteKit = 0,
        kRouteMaster,
        kRouteBpm,
        kRouteSwing,
        kRouteLength,
        kRouteHumanize,
        kRouteFxDrive,
        kRouteFxCrush,
        kRouteFxDown,
        kRouteFxTone,
        kRouteFxLowCut,
        kRouteFxMode,
        kRouteFxWobble,
        kRouteFxWobbleRate,
        kRouteFxNoise,
        kRouteFxComp,
        kRouteFxBypass,
        kRoutePreOn,
        kRoutePreModel,
        kRoutePreDrive,
        kRoutePreOut,
        kRouteSumOn,
        kRouteSumDrive,
        kRouteSumNoise,
        kRoutePadBase = 32,
        kRouteDesignBase = 256,
    };

    static constexpr std::uint32_t kStateMagic = 0x4F4D5244u; // "DRMO"
    static constexpr std::uint16_t kStateVersion = 7;
    // Embedded user samples travel inside the project state so a session opens
    // on another machine without the sample folder. Kept to a budget hosts
    // handle well (JUCE/VST3 guidance: ~5-10 MB state blobs are safe).
    static constexpr std::size_t kMaxEmbedBytes = 6u * 1024u * 1024u;

    static std::string padParamId(int pad, const char* name) {
        std::string id = pad < drumo::kNumPads ? "pad." : "fxpad.";
        const int number = pad < drumo::kNumPads ? pad + 1 : pad - drumo::kNumPads + 1;
        const int tens = number / 10;
        const int ones = number % 10;
        id += static_cast<char>('0' + tens);
        id += static_cast<char>('0' + ones);
        id += '.';
        id += name;
        return id;
    }

    static void appendInt(std::string& out, int value) {
        char buffer[16]{};
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
        out.append(buffer, result.ptr);
    }

    static void appendEscaped(std::string& out, std::string_view text) {
        for (const char c : text) {
            const auto value = static_cast<unsigned char>(c);
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (value < 0x20) {
                // Control characters are not valid raw in JSON strings.
                static constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out += kHex[(value >> 4) & 0x0f];
                out += kHex[value & 0x0f];
            } else {
                out += c;
            }
        }
    }

    static void appendFloat(std::string& out, float value, int decimals) {
        char buffer[32]{};
        if (!std::isfinite(value)) value = 0.0f;
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value,
                                          std::chars_format::fixed, decimals);
        if (result.ec == std::errc{}) out.append(buffer, result.ptr);
    }

    static bool readString(StateReader& reader, std::string& out) {
        std::uint32_t length = 0;
        if (!reader.readU32(length)) return false;
        if (length > 8192u) return false; // corrupted state: refuse absurd strings
        out.clear();
        out.reserve(length);
        for (std::uint32_t i = 0; i < length; ++i) {
            std::uint8_t byte = 0;
            if (!reader.readU8(byte)) return false;
            out.push_back(static_cast<char>(byte));
        }
        return true;
    }

    // Snaps every pitched drum pad to the nearest note of the given key root by
    // writing its Tune parameter (the adapter pushes the change to the host).
    void tuneToKey(int root) {
        root = ((root % 12) + 12) % 12;
        const drumo::UserSampleBank* user = engine_.userBank();
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            // A user-loaded one-shot has no detected pitch: leave its tune alone.
            if (user != nullptr && user->views[static_cast<std::size_t>(pad)].valid()) continue;
            const drumo::bank::PadInfo& info = engine_.kitInfo().pads[pad];
            if (info.sample < 0) continue;
            const float hz = engine_.bank().sample(info.sample).detectedHz;
            if (!(hz > 0.0f)) continue;

            const float midi = 69.0f + 12.0f * std::log2(hz / 440.0f);
            int delta = (root - static_cast<int>(std::lround(midi)) % 12 + 12) % 12;
            if (delta > 6) delta -= 12;
            const float tune = static_cast<float>(delta);

            const ParamIndex index = params_.find(padParamId(pad, "tune"));
            if (index == kInvalidParam || index >= kNumParams) continue;
            targets_[static_cast<std::size_t>(index)].store(tune, std::memory_order_relaxed);
            applyRoute(route_[static_cast<std::size_t>(index)], tune);
        }
    }

    static bool parsePair(std::string_view text, int& first, int& second) {
        const std::size_t comma = text.find(',');
        if (comma == std::string_view::npos) return false;
        const std::string_view a = text.substr(0, comma);
        const std::string_view b = text.substr(comma + 1);
        const auto resultA = std::from_chars(a.data(), a.data() + a.size(), first);
        const auto resultB = std::from_chars(b.data(), b.data() + b.size(), second);
        return resultA.ec == std::errc{} && resultB.ec == std::errc{};
    }

    static bool parsePairFloat(std::string_view text, int& first, float& second) {
        const std::size_t comma = text.find(',');
        if (comma == std::string_view::npos) return false;
        const std::string_view a = text.substr(0, comma);
        const std::string_view b = text.substr(comma + 1);
        const auto resultA = std::from_chars(a.data(), a.data() + a.size(), first);
        const auto resultB = std::from_chars(b.data(), b.data() + b.size(), second);
        return resultA.ec == std::errc{} && resultB.ec == std::errc{};
    }

    // Generates a break on the canonical layout, then maps its pads onto the
    // current kit by role: 22 of the 24 kits do not use the TR-808 pad order
    // (e.g. CR-78 puts the snare on pad 3 and the hat on pad 8), so writing
    // the canonical indices straight into the pattern would fire the wrong
    // sounds on those kits. Missing roles are dropped rather than misplaced.
    void generateBreakForKit(const drumo::BreakParams& params) {
        drumo::PatternStore generated;
        drumo::generateBreak(generated, params);

        const drumo::bank::KitInfo& kit = engine_.kitInfo();
        const auto roleAt = [&kit](int pad) -> std::string_view {
            return kit.pads[pad].role != nullptr ? std::string_view(kit.pads[pad].role)
                                                 : std::string_view();
        };
        const auto findRole = [&](std::initializer_list<std::string_view> names,
                                  int occurrence) -> int {
            for (const auto name : names) {
                int seen = 0;
                int first = -1;
                for (int pad = 0; pad < kPadCount; ++pad) {
                    if (roleAt(pad) != name) continue;
                    if (first < 0) first = pad;
                    if (seen == occurrence) return pad;
                    ++seen;
                }
                if (first >= 0) return first; // fewer occurrences: reuse the first
            }
            return -1;
        };

        // Canonical pad -> kit pad (role based).
        std::array<int, drumo::kNumPads> map{};
        map[0] = findRole({"kick"}, 0);
        map[1] = findRole({"snare"}, 0);
        map[2] = findRole({"rim"}, 0);
        map[3] = findRole({"clap"}, 0);
        map[4] = findRole({"hat"}, 0);
        map[5] = findRole({"hat"}, 1);
        map[6] = findRole({"tom"}, 0);
        map[7] = findRole({"tom"}, 1);
        map[8] = findRole({"tom"}, 2);
        map[9] = findRole({"conga", "perc", "tom"}, 0);
        map[10] = findRole({"cowbell", "wood", "perc"}, 0);
        map[11] = findRole({"tamb", "shaker", "perc"}, 0);
        map[12] = findRole({"shaker", "perc", "hat"}, 0);
        map[13] = findRole({"crash"}, 0);
        map[14] = findRole({"ride", "crash"}, 0);
        map[15] = findRole({"rim", "clap"}, 0);

        auto& destination = engine_.pattern();
        destination.clear();
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            const std::uint64_t bits = generated.stepBits(step);
            if (bits == 0) continue;
            for (int pad = 0; pad < drumo::kNumPads; ++pad) {
                const int velocity = static_cast<int>((bits >> (pad * 4)) & 0xFull);
                if (velocity == 0 || map[pad] < 0) continue;
                if (velocity > destination.velocity(map[pad], step)) {
                    destination.setVelocity(map[pad], step, velocity);
                }
            }
        }
        destination.setAccents(generated.accents());
    }

    // ------------------------------------------------------------ undo/redo --
    // Pattern edits and per-channel feel are plugin state (not host
    // parameters), so the host undo stack never covers them. Snapshots are
    // small (steps + accents + feel), message-thread only.
    struct PatternSnapshot {
        std::array<std::uint64_t, drumo::kNumSteps> steps{};
        std::uint32_t accents = 0;
        std::array<float, drumo::kNumPads> swing{};
        std::array<float, drumo::kNumPads> nudge{};
    };
    static constexpr int kUndoDepth = 32;

    PatternSnapshot capturePattern() const noexcept {
        PatternSnapshot snapshot;
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            snapshot.steps[static_cast<std::size_t>(step)] = engine_.pattern().stepBits(step);
        }
        snapshot.accents = engine_.pattern().accents();
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            snapshot.swing[static_cast<std::size_t>(pad)] = engine_.padSwing(pad);
            snapshot.nudge[static_cast<std::size_t>(pad)] = engine_.padNudgeMs(pad);
        }
        return snapshot;
    }

    void restorePattern(const PatternSnapshot& snapshot) noexcept {
        for (int step = 0; step < drumo::kNumSteps; ++step) {
            engine_.pattern().setStepBits(step, snapshot.steps[static_cast<std::size_t>(step)]);
        }
        engine_.pattern().setAccents(snapshot.accents);
        for (int pad = 0; pad < drumo::kNumPads; ++pad) {
            engine_.setPadSwing(pad, snapshot.swing[static_cast<std::size_t>(pad)]);
            engine_.setPadNudgeMs(pad, snapshot.nudge[static_cast<std::size_t>(pad)]);
        }
    }

    // `coalesceKey` != 0 folds consecutive edits of the same control (slider
    // drags) into one undo entry.
    void pushUndo(int coalesceKey = 0) noexcept {
        if (coalesceKey != 0 && coalesceKey == lastCoalesceKey_ && undoCount_ > 0) return;
        if (undoCount_ >= kUndoDepth) {
            for (int i = 1; i < kUndoDepth; ++i) {
                undoStack_[static_cast<std::size_t>(i - 1)] =
                    undoStack_[static_cast<std::size_t>(i)];
            }
            undoCount_ = kUndoDepth - 1;
        }
        undoStack_[static_cast<std::size_t>(undoCount_++)] = capturePattern();
        redoCount_ = 0;
        lastCoalesceKey_ = coalesceKey;
    }

    // ------------------------------------------------------ factory presets --
    // Built-in starting points: kit, break style (-1 = demo groove), intensity,
    // seed and global swing. State-based recall, independent of host program
    // lists; users save their own via the adapter's preset files.
    struct FactoryPreset {
        const char* name;
        int kit;
        int breakStyle;
        float intensity;
        unsigned int seed;
        float swing;
    };
    static constexpr FactoryPreset kFactoryPresets[] = {
        {"Tr-808 Initial", 0, -1, 0.0f, 0u, 0.0f},
        {"Amen 808", 0, drumo::kBreakAmen, 0.6f, 7u, 0.0f},
        {"Funky Drummer 909", 13, drumo::kBreakFunkyDrummer, 0.7f, 11u, 0.0f},
        {"Impeach MPC", 14, drumo::kBreakImpeach, 0.5f, 5u, 0.1f},
        {"Levee CR-78", 3, drumo::kBreakLevee, 0.5f, 3u, 0.0f},
        {"Boom Bap SP-12", 15, drumo::kBreakBoomBap, 0.6f, 9u, 0.15f},
        {"Jungle Break", 13, drumo::kBreakJungle, 0.8f, 21u, 0.0f},
        {"Minipops Groove", 8, drumo::kBreakAmen, 0.5f, 17u, 0.1f},
    };
    static constexpr int kNumFactoryPresets =
        static_cast<int>(sizeof(kFactoryPresets) / sizeof(kFactoryPresets[0]));

    void setParamPlain(const char* id, float plain) noexcept {
        const ParamIndex index = params_.find(id);
        if (index == kInvalidParam || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plain, std::memory_order_relaxed);
        applyRoute(route_[static_cast<std::size_t>(index)], plain);
    }

    void applyFactoryPreset(int index) {
        if (index < 0 || index >= kNumFactoryPresets) return;
        const FactoryPreset& preset = kFactoryPresets[index];
        setParamPlain("kit", static_cast<float>(preset.kit));
        setParamPlain("swing", preset.swing);
        if (preset.breakStyle < 0) {
            fillDemoPattern();
        } else {
            generateBreakForKit(
                drumo::BreakParams{preset.breakStyle, preset.intensity, preset.seed});
        }
        undoCount_ = 0;
        redoCount_ = 0;
        lastCoalesceKey_ = 0;
        currentPreset_ = index;
    }

    // One-touch starting groove: kick on the quarters, snare on 2 and 4, hats on    // the 8ths, a clap pickup and accents on the downbeats. Roles come from the
    // current kit so the demo never lands on an empty pad.
    void fillDemoPattern() {
        auto& pattern = engine_.pattern();
        pattern.clear();
        const drumo::bank::KitInfo& kit = engine_.kitInfo();
        const auto padForRole = [&kit](std::string_view role, int fallback) {
            for (int pad = 0; pad < kPadCount; ++pad) {
                if (std::string_view(kit.pads[pad].role) == role) return pad;
            }
            return fallback;
        };
        const int kick = padForRole("kick", 0);
        const int snare = padForRole("snare", 1);
        const int hat = padForRole("hat", 4);
        const int clap = padForRole("clap", 3);
        const auto add = [&pattern](int step, int pad) {
            pattern.setStep(step, static_cast<std::uint16_t>(pattern.stepMask(step) | (1u << pad)));
        };
        for (int step = 0; step < drumo::kNumSteps; step += 4) add(step, kick);
        add(4, snare);
        add(12, snare);
        for (int step = 0; step < drumo::kNumSteps; step += 2) add(step, hat);
        add(7, clap);
        add(14, hat);
        pattern.setAccents(0x1111u);
    }

    void applyRoute(int route, float value) noexcept {
        if (route == kRouteNone) return;
        if (route == kRouteKit) {
            engine_.setKit(static_cast<int>(std::lround(value)));
            return;
        }
        if (route == kRouteMaster) {
            engine_.setMasterDb(value);
            return;
        }
        if (route == kRouteBpm) {
            engine_.setBpm(value);
            return;
        }
        if (route == kRouteSwing) {
            engine_.setSwing(value);
            return;
        }
        if (route == kRouteLength) {
            engine_.setLength(static_cast<int>(std::lround(value)));
            return;
        }
        if (route == kRouteHumanize) {
            engine_.setHumanize(value);
            return;
        }
        if (route == kRouteFxDrive) {
            engine_.setFxDrive(value);
            return;
        }
        if (route == kRouteFxCrush) {
            engine_.setFxCrush(value);
            return;
        }
        if (route == kRouteFxDown) {
            engine_.setFxDownsample(value);
            return;
        }
        if (route == kRouteFxTone) {
            engine_.setFxTone(value);
            return;
        }
        if (route == kRouteFxLowCut) {
            engine_.setFxLowCut(value);
            return;
        }
        if (route == kRouteFxMode) {
            engine_.setFxDriveMode(static_cast<int>(std::lround(value)));
            return;
        }
        if (route == kRouteFxWobble) {
            engine_.setFxWobble(value);
            return;
        }
        if (route == kRouteFxWobbleRate) {
            engine_.setFxWobbleRate(value);
            return;
        }
        if (route == kRouteFxNoise) {
            engine_.setFxNoise(value);
            return;
        }
        if (route == kRouteFxComp) {
            engine_.setFxComp(value);
            return;
        }
        if (route == kRouteFxBypass) {
            engine_.setFxBypass(value > 0.5f);
            return;
        }
        if (route == kRoutePreOn) {
            engine_.setPreampOn(value > 0.5f);
            return;
        }
        if (route == kRoutePreModel) {
            engine_.setPreampModel(static_cast<int>(std::lround(value)));
            return;
        }
        if (route == kRoutePreDrive) {
            engine_.setPreampDrive(value);
            return;
        }
        if (route == kRoutePreOut) {
            engine_.setPreampOutDb(value);
            return;
        }
        if (route == kRouteSumOn) {
            engine_.setSummingOn(value > 0.5f);
            return;
        }
        if (route == kRouteSumDrive) {
            engine_.setSummingDrive(value);
            return;
        }
        if (route == kRouteSumNoise) {
            engine_.setSummingNoiseDb(value);
            return;
        }
        if (route >= kRouteDesignBase) {
            const int offset = route - kRouteDesignBase;
            engine_.setDesignParam(offset / 8, offset % 8, value);
            return;
        }
        const int offset = route - kRoutePadBase;
        engine_.setPadParam(offset / 8, offset % 8, value);
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    Scope scope_;
    drumo::DrumEngine engine_;

    std::array<std::atomic<float>, kNumParams> targets_{};
    std::array<std::int16_t, kNumParams> route_{};

    // User sample folder (message thread only; also saved in the state).
    std::string userFolder_;
    std::string userFxFolder_;
    std::string userFolderError_;
    // Master copy of the loaded user slots (16 drums + 8 FX); the engine owns
    // the published immutable generations.
    std::array<std::vector<std::int16_t>, drumo::kNumUserPads> userPcm_;
    std::array<float, drumo::kNumUserPads> userRates_{};
    std::array<std::string, drumo::bank::kNumFxPads> userFxNames_;
    std::array<std::string, drumo::kNumPads> userDrumNames_;

    // Plugin-owned undo/redo (pattern + feel) and the current factory preset.
    std::array<PatternSnapshot, kUndoDepth> undoStack_{};
    std::array<PatternSnapshot, kUndoDepth> redoStack_{};
    int undoCount_ = 0;
    int redoCount_ = 0;
    int lastCoalesceKey_ = 0;
    int currentPreset_ = -1;

    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    MeterIndex meterStep_ = kInvalidMeter;
    MeterIndex meterClock_ = kInvalidMeter;
    MeterIndex meterGr_ = kInvalidMeter;
};

} // namespace opk::plugins
