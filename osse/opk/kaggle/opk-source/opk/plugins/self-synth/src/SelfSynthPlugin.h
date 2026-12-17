#pragma once

// Self-Synth on OPK.
//
// The portable Self-Synth core (music theory, generator, harness, taste,
// analysis, engine/DSP, session, log) is vendored unchanged under
// plugins/self-synth/core. This header re-expresses the JUCE VST shell
// (shells/vst/source/PluginProcessor.*) on opk::Plugin:
//
//   - host parameters are the nine the JUCE build exposes: `seed` + 8 macros;
//   - the audio thread runs the same bar/step clock and engine render;
//   - a plugin-owned worker thread generates and advances the session, and
//     publishes progressions through three rotating slots (audio reads the
//     active index only);
//   - the UI protocol is the original JSON message set, carried through
//     uiAction("bridge", <json>) and uiStateJson().
//
// Licensing: Self-Synth is AGPL-3.0 upstream; the owner relicensed it for OPK
// (see specs/self-synth.md and PROVENANCE.md).

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>
#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "selfsynth/analysis/analyzer.hpp"
#include "selfsynth/analysis/profile.hpp"
#include "selfsynth/engine/engine.hpp"
#include "selfsynth/engine/master_strip.hpp"
#include "selfsynth/engine/pack.hpp"
#include "selfsynth/generator/functional_model.hpp"
#include "selfsynth/generator/generator.hpp"
#include "selfsynth/harness/harness.hpp"
#include "selfsynth/log/records.hpp"
#include "selfsynth/log/session_log.hpp"
#include "selfsynth/music/arrangement.hpp"
#include "selfsynth/music/chord.hpp"
#include "selfsynth/music/key.hpp"
#include "selfsynth/music/pitch.hpp"
#include "selfsynth/session/editing.hpp"
#include "selfsynth/session/port.hpp"
#include "selfsynth/session/runner.hpp"
#include "selfsynth/taste/mapper.hpp"
#include "selfsynth/taste/profile.hpp"

#include "opk_params.generated.h"

namespace opk::plugins {

class SelfSynthPlugin final : public Plugin {
  public:
    // Same host-visible parameters and order as the JUCE build: seed, then the
    // eight macros (macroBrightness..macroTone, snake_cased).
    enum Param : int {
        kSeed = 0,
        kMacroBrightness,
        kMacroWidth,
        kMacroCharacter,
        kMacroSpace,
        kMacroMotion,
        kMacroDrive,
        kMacroDepth,
        kMacroTone,
        kNumParams,
    };

    static constexpr int kMacroCount = 8;

    SelfSynthPlugin()
        : generator_(model_, selfsynth::harness::Harness::universal(), selfsynth::generator::Preset{}, true),
          feedbackMapper_(profile_.profile_prior()) {
        static_assert(opk::generated::kSelfSynthParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerSelfSynthParams(params_);
        opk::generated::registerSelfSynthMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        // A fresh instance gets a unique log key, like the JUCE build's Uuid.
        sessionConfig_.id = makeSessionId();
        sessionConfig_.seed = 1;
        tempoBpm_.store(sessionConfig_.tempo_bpm, std::memory_order_relaxed);
        selfsynth::engine::EngineConfig config{};
        config.seed = sessionConfig_.seed;
        engine_.prepare(config);
    }

    ~SelfSynthPlugin() override {
        workerRunning_.store(false, std::memory_order_release);
        if (worker_.joinable()) worker_.join();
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

    void prepare(const PrepareContext& context) override {
        std::lock_guard<std::recursive_mutex> lock(stateMutex_);
        sampleRate_ = std::max(1.0, context.sampleRate);

        selfsynth::engine::EngineConfig config{};
        config.sample_rate = sampleRate_;
        config.max_voices = 24;
        config.seed = sessionConfig_.seed;
        engine_.prepare(config);
        engine_.set_master_gain(1.0f);
        applyTasteToEngine();

        stepsPerBar_ = std::max(1, sessionConfig_.beats_per_bar * 4);
        tempoBpm_.store(std::max(20.0, sessionConfig_.tempo_bpm), std::memory_order_relaxed);
        samplesPerStep_ = (60.0 / (tempoBpm_.load(std::memory_order_relaxed) * 4.0)) * sampleRate_;
        samplesUntilStep_ = samplesPerStep_;
        stepInBar_ = 0;
        barInProgression_ = 0;

        monoScratch_.assign(static_cast<std::size_t>(std::max(64, context.maxBlockSize)), 0.0F);

        openSessionLog();
        startWorker();
        reset();
    }

    void reset() override {
        engine_.all_notes_off();
        barArrangement_.clear();
        for (auto& pending : pendingDrums_) pending = PendingDrum{};
        auditionRequest_.store(-1, std::memory_order_relaxed);
        auditionRemaining_ = 0;
        for (int i = 0; i < meters_.size(); ++i) {
            meters_.setValue(i, meters_.info(i).min);
        }
        scope_.clear();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;
        const int frames = audio.numFrames;
        if (frames <= 0) return;

        // 1. Host parameter automation -> plain targets, then the macro map.
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }
        applyMacroParams();

        // 2. Note / MIDI events. OPK events carry no channel, so parts route by
        //    register (the JUCE shell's channel-1 fallback).
        for (const Event& event : events) {
            switch (event.type) {
            case EventType::NoteOn:
                if (event.note >= 0 && event.note <= 127) {
                    if (event.value > 0.0f) {
                        engine_.note_on(event.note, std::clamp(event.value, 0.0f, 1.0f),
                                        partForNote(event.note));
                    } else {
                        engine_.note_off(event.note, partForNote(event.note));
                    }
                }
                break;
            case EventType::NoteOff:
                if (event.note >= 0 && event.note <= 127) {
                    engine_.note_off(event.note, partForNote(event.note));
                }
                break;
            case EventType::Midi:
                if ((event.midi[0] & 0xF0) == 0xB0) {
                    const int controller = event.midi[1];
                    if (controller == 120 || controller == 123) engine_.all_notes_off();
                }
                break;
            default:
                break;
            }
        }

        // 3. Host tempo / transport (the JUCE shell reads the play head).
        double beatsPerMinute = std::max(20.0, tempoBpm_.load(std::memory_order_relaxed));
        if (context.transport.bpm > 0.0) beatsPerMinute = std::max(20.0, context.transport.bpm);
        bool isPlaying = context.transport.playing;
        if (paused_.load(std::memory_order_relaxed)) isPlaying = false;
        samplesPerStep_ = (60.0 / (beatsPerMinute * 4.0)) * sampleRate_;
        if (samplesPerStep_ < 1.0) samplesPerStep_ = 1.0;

        // The engine writes, not adds: still clear like the JUCE shell so a
        // host buffer with stale data can never leak into the output.
        for (int channel = 0; channel < audio.numChannels; ++channel) {
            if (audio.channels[channel] != nullptr) {
                std::fill_n(audio.channels[channel], static_cast<std::size_t>(frames), 0.0f);
            }
        }

        float* const left = audio.channels[0];
        if (left == nullptr) return;
        const bool mono = audio.numChannels == 1;
        float* const right = mono ? monoScratch_.data() : audio.channels[1];
        if (right == nullptr && !mono) return;
        const int monoCapacity = static_cast<int>(monoScratch_.size());

        // 4. Audition request (message thread -> audio thread).
        const int audition = auditionRequest_.exchange(-1, std::memory_order_acq_rel);
        if (audition >= 0) {
            for (int index = 0; index < auditionNoteCount_; ++index) {
                engine_.note_off(auditionNotes_[static_cast<std::size_t>(index)], auditionPart_);
            }
            auditionNoteCount_ = 0;
            auditionPart_ = static_cast<selfsynth::engine::PartId>(audition);
            if (auditionPart_ == selfsynth::engine::PartId::drums) {
                engine_.trigger(selfsynth::engine::DrumType::kick, 0.9F);
                engine_.trigger(selfsynth::engine::DrumType::snare, 0.7F);
                engine_.trigger(selfsynth::engine::DrumType::hat, 0.55F);
            } else {
                const int base = auditionPart_ == selfsynth::engine::PartId::bass ? 36 : 60;
                auditionNotes_[0] = base;
                auditionNotes_[1] = base + (auditionPart_ == selfsynth::engine::PartId::bass ? 7 : 4);
                auditionNotes_[2] = base + (auditionPart_ == selfsynth::engine::PartId::bass ? 12 : 7);
                auditionNoteCount_ = 3;
                for (int index = 0; index < auditionNoteCount_; ++index) {
                    engine_.note_on(auditionNotes_[static_cast<std::size_t>(index)], 0.8F,
                                    auditionPart_);
                }
            }
            auditionRemaining_ = static_cast<int>(sampleRate_ * 0.45);
        } else if (auditionRemaining_ > 0) {
            auditionRemaining_ -= frames;
            if (auditionRemaining_ <= 0) {
                for (int index = 0; index < auditionNoteCount_; ++index) {
                    engine_.note_off(auditionNotes_[static_cast<std::size_t>(index)],
                                     auditionPart_);
                }
                auditionNoteCount_ = 0;
            }
        }

        // 5. Render in step-sized chunks so triggers land sample-accurately.
        int position = 0;
        while (position < frames) {
            const auto remaining = static_cast<double>(frames - position);
            auto untilStep = std::max(1.0, std::floor(samplesUntilStep_));
            for (const auto& pending : pendingDrums_) {
                if (pending.drum >= 0) {
                    untilStep = std::min(untilStep,
                                         static_cast<double>(std::max(1, pending.remaining)));
                }
            }
            auto chunk = static_cast<int>(std::min(remaining, untilStep));
            if (mono) chunk = std::min(chunk, monoCapacity);
            if (chunk <= 0) break;

            if (mono) {
                engine_.render(left + position, right, chunk);
                std::copy_n(right, chunk, left + position);
            } else {
                engine_.render(left + position, right + position, chunk);
            }
            position += chunk;
            samplesUntilStep_ -= static_cast<double>(chunk);
            servicePendingDrums(chunk);

            if (isPlaying && samplesUntilStep_ <= 0.0) {
                samplesUntilStep_ = samplesPerStep_;
                advanceStep();
            } else if (!isPlaying) {
                samplesUntilStep_ = samplesPerStep_;
            }
        }

        // 6. Scope + meters.
        for (int i = 0; i < frames; ++i) {
            scope_.write(left[i], mono ? left[i] : right[i]);
        }
        activeVoices_.store(engine_.active_voices(), std::memory_order_relaxed);
        const float peak = engine_.master_peak();
        const float db = 20.0f * std::log10(std::max(peak, 1.0e-6f));
        meters_.setValue(meterL_, db);
        meters_.setValue(meterR_, db);
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index >= 0 && index < kNumParams) {
            targets_[static_cast<std::size_t>(index)].store(plainValue,
                                                           std::memory_order_relaxed);
            if (index == kSeed) {
                pushCmd(CmdPacket{Cmd::setSeed, selfsynth::taste::Button::mix,
                                  static_cast<std::uint64_t>(
                                      std::clamp(static_cast<int>(std::lround(plainValue)), 1,
                                                 999999)),
                                  0, 0.0, false, {}});
            }
        }
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---- State: the original JSON document, version-guarded, as one string --
    void saveState(StateWriter& writer) const override {
        const std::string json = stateJson();
        writer.writeString(json);
    }

    bool loadState(StateReader& reader) override {
        std::string_view text;
        if (!reader.readString(text)) return false;
        return applyStateJson(text);
    }

    // ---- UI protocol ------------------------------------------------------
    // The original bridge pushes frames asynchronously; the OPK bridge is
    // pull-based, so worker frames (notices, ingest verdicts) are queued and
    // handed out by the next uiStateJson() call, one at a time.
    std::string uiStateJson() override { return takeFrameOrSnapshot(); }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId != "bridge") return uiStateJson();

        const auto parsed = nlohmann::json::parse(payload, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) return uiStateJson();
        dispatch(parsed);
        return takeFrameOrSnapshot();
    }

  private:
    // ---- Command ring (UI -> worker), trivially copyable packets ------------
    enum class Cmd : std::uint8_t {
        next,
        keep,
        feedback,
        setSeed,
        regenerateBar,
        setPaused,
        portIn,
        importReference,
        ingestSource,
    };
    struct CmdPacket {
        Cmd kind{Cmd::next};
        selfsynth::taste::Button button{selfsynth::taste::Button::mix};
        std::uint64_t seed{1};
        int bar{0};
        double ratio{0.0};
        bool paused{false};
        std::array<char, 96> text{};
    };

    static constexpr int kCmdRingSize = 64;
    static constexpr int kProgressionSlots = 3;

    // ---- Helpers -----------------------------------------------------------
    static std::string makeSessionId() {
        static std::atomic<std::uint64_t> counter{0};
        auto mixed = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        mixed ^= counter.fetch_add(1, std::memory_order_relaxed) * 0x9E3779B97F4A7C15ULL;
        mixed = (mixed ^ (mixed >> 30)) * 0xBF58476D1CE4E5B9ULL;
        mixed = (mixed ^ (mixed >> 27)) * 0x94D049BB133111EBULL;
        mixed ^= mixed >> 31;
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "session-%016llx",
                      static_cast<unsigned long long>(mixed));
        return buffer;
    }

    static selfsynth::engine::PartId partForNote(int note) noexcept {
        return note < 48 ? selfsynth::engine::PartId::bass : selfsynth::engine::PartId::lead;
    }

    float raw(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ---- Frame queue (worker -> UI, pull model) ----------------------------
    std::string takeFrameOrSnapshot() {
        {
            std::lock_guard<std::mutex> lock(frameMutex_);
            if (!pendingFrame_.empty()) {
                std::string frame = std::move(pendingFrame_);
                pendingFrame_.clear();
                return frame;
            }
        }
        return snapshotJson();
    }

    void postFrame(std::string frame) {
        std::lock_guard<std::mutex> lock(frameMutex_);
        pendingFrame_ = std::move(frame);
    }

    static std::string noticeJson(const std::string& message) {
        return nlohmann::json{{"type", "notice"}, {"message", message}}.dump();
    }

    static std::string ingestJson(const std::string& id, const char* status,
                                  const std::string& detail) {
        return nlohmann::json{
            {"type", "ingest"}, {"id", id}, {"status", status}, {"detail", detail}}
            .dump();
    }

    // ---- WAV / base64 ingestion (port of the JUCE shell's decoders) --------
    static int base64Value(char character) noexcept {
        if (character >= 'A' && character <= 'Z') return character - 'A';
        if (character >= 'a' && character <= 'z') return character - 'a' + 26;
        if (character >= '0' && character <= '9') return character - '0' + 52;
        if (character == '+' || character == '-') return 62;
        if (character == '/' || character == '_') return 63;
        return -1;
    }

    static std::vector<std::uint8_t> decodeBase64(const std::string& text) {
        std::vector<std::uint8_t> bytes;
        bytes.reserve(text.size() * 3 / 4);
        std::uint32_t accumulator = 0;
        int bits = 0;
        for (const auto character : text) {
            const auto value = base64Value(character);
            if (value < 0) continue;
            accumulator = (accumulator << 6) | static_cast<std::uint32_t>(value);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                bytes.push_back(static_cast<std::uint8_t>((accumulator >> bits) & 0xFFU));
            }
        }
        return bytes;
    }

    static std::uint32_t readU16(const std::uint8_t* bytes) noexcept {
        return static_cast<std::uint32_t>(bytes[0]) |
               (static_cast<std::uint32_t>(bytes[1]) << 8U);
    }

    static std::uint32_t readU32(const std::uint8_t* bytes) noexcept {
        return static_cast<std::uint32_t>(bytes[0]) |
               (static_cast<std::uint32_t>(bytes[1]) << 8U) |
               (static_cast<std::uint32_t>(bytes[2]) << 16U) |
               (static_cast<std::uint32_t>(bytes[3]) << 24U);
    }

    struct DecodedWav {
        std::vector<float> mono;
        std::vector<float> left;
        std::vector<float> right;
        double sampleRate{48000.0};
    };

    // Minimal RIFF reader: PCM 16/24/32-bit and IEEE float 32, any channel
    // count folded to mono (the JUCE shell's decoder, unchanged in behaviour).
    static std::optional<DecodedWav> decodeWav(const std::vector<std::uint8_t>& bytes) {
        if (bytes.size() < 44 || std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
            std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
            return std::nullopt;
        }
        std::uint16_t format = 0;
        std::uint16_t channels = 0;
        std::uint16_t bits = 0;
        std::uint32_t rate = 0;
        std::size_t dataOffset = 0;
        std::size_t dataSize = 0;

        std::size_t offset = 12;
        while (offset + 8 <= bytes.size()) {
            const auto* name = bytes.data() + offset;
            const auto size = static_cast<std::size_t>(readU32(bytes.data() + offset + 4));
            offset += 8;
            const auto available = std::min(size, bytes.size() - offset);
            if (std::memcmp(name, "fmt ", 4) == 0 && available >= 16) {
                format = static_cast<std::uint16_t>(readU16(bytes.data() + offset));
                channels = static_cast<std::uint16_t>(readU16(bytes.data() + offset + 2));
                rate = readU32(bytes.data() + offset + 4);
                bits = static_cast<std::uint16_t>(readU16(bytes.data() + offset + 14));
            } else if (std::memcmp(name, "data", 4) == 0) {
                dataOffset = offset;
                dataSize = available;
            }
            offset += available + (available & 1U);
        }

        if (channels == 0 || rate == 0 || dataSize == 0) return std::nullopt;
        const auto bytesPerSample = static_cast<std::size_t>(bits) / 8U;
        if (bytesPerSample == 0) return std::nullopt;
        const auto frames = dataSize / (bytesPerSample * channels);
        if (frames == 0) return std::nullopt;
        const bool supported = (format == 1 && (bits == 16 || bits == 24 || bits == 32)) ||
                               (format == 3 && bits == 32);
        if (!supported) return std::nullopt;

        DecodedWav decoded;
        decoded.sampleRate = static_cast<double>(rate);
        decoded.mono.resize(frames);
        decoded.left.resize(frames);
        decoded.right.resize(frames);

        const auto* data = bytes.data() + dataOffset;
        for (std::size_t frame = 0; frame < frames; ++frame) {
            double sum = 0.0;
            double first = 0.0;
            double second = 0.0;
            for (std::uint16_t channel = 0; channel < channels; ++channel) {
                const auto* sample =
                    data + (frame * channels + static_cast<std::size_t>(channel)) *
                               bytesPerSample;
                double value = 0.0;
                if (format == 3) {
                    float raw = 0.0F;
                    std::memmove(&raw, sample, sizeof(float));
                    value = static_cast<double>(raw);
                } else if (bits == 16) {
                    const auto raw = static_cast<std::int16_t>(readU16(sample));
                    value = static_cast<double>(raw) / 32768.0;
                } else if (bits == 24) {
                    auto raw = static_cast<std::int32_t>(readU16(sample)) |
                               (static_cast<std::int32_t>(sample[2]) << 16);
                    if ((raw & 0x800000) != 0) raw |= ~0xFFFFFF;
                    value = static_cast<double>(raw) / 8388608.0;
                } else {
                    const auto raw = static_cast<std::int32_t>(readU32(sample));
                    value = static_cast<double>(raw) / 2147483648.0;
                }
                if (channel == 0) {
                    first = value;
                } else if (channel == 1) {
                    second = value;
                }
                sum += value;
            }
            decoded.mono[frame] = static_cast<float>(sum / static_cast<double>(channels));
            decoded.left[frame] = static_cast<float>(channels > 1 ? first : decoded.mono[frame]);
            decoded.right[frame] = static_cast<float>(channels > 1 ? second : decoded.mono[frame]);
        }
        return decoded;
    }

    static std::vector<std::uint8_t> readFileBytes(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in.is_open()) return {};
        in.seekg(0, std::ios::end);
        const auto length = in.tellg();
        if (length <= 0 || length > 64 * 1024 * 1024) return {};
        in.seekg(0, std::ios::beg);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return bytes;
    }

    static auto drumTypeForName(std::string_view name)
        -> std::optional<selfsynth::engine::DrumType> {
        using selfsynth::engine::DrumType;
        if (name == "kick") return DrumType::kick;
        if (name == "snare") return DrumType::snare;
        if (name == "hat") return DrumType::hat;
        if (name == "clap") return DrumType::clap;
        return std::nullopt;
    }

    // ---- Visualiser frame (port of PluginProcessor::visualJson) ------------
    std::string visualJson() {
        selfsynth::engine::SpectrumFrame frame;
        (void)engine_.analyse(frame); // a silent frame is honest

        auto bands = nlohmann::json::array();
        for (const float value : frame.bands) bands.push_back(value);
        auto wave = nlohmann::json::array();
        for (const float value : frame.wave) wave.push_back(value);
        auto partPeaks = nlohmann::json::array();
        auto partRms = nlohmann::json::array();
        for (const auto part : selfsynth::engine::all_parts) {
            partPeaks.push_back(engine_.part_peak(part));
            partRms.push_back(engine_.part_rms(part));
        }

        nlohmann::json data;
        data["bands"] = std::move(bands);
        data["wave"] = std::move(wave);
        data["rms"] = frame.rms;
        data["peak"] = engine_.master_peak();
        data["partPeaks"] = std::move(partPeaks);
        data["partRms"] = std::move(partRms);
        data["frame"] = frame.frame;
        return nlohmann::json{{"type", "visual"}, {"data", std::move(data)}}.dump();
    }

    // ---- Pack browser frame (port of PluginProcessor::packJson) ------------
    std::string packJson() const {
        const auto packs = selfsynth::engine::all_packs();
        if (packs.empty()) return nlohmann::json{{"type", "pack"}, {"data", nullptr}}.dump();
        const auto currentPatchId = engine_.active_patch_id();

        const selfsynth::engine::PackDescriptor* activePack = &packs.front();
        for (const auto& pack : packs) {
            for (const auto& patch : pack.patches) {
                if (patch.id == currentPatchId) {
                    activePack = &pack;
                    break;
                }
            }
        }

        auto libraries = nlohmann::json::array();
        for (const auto& pack : packs) {
            libraries.push_back({{"id", std::string(pack.id)},
                                 {"name", std::string(pack.name)},
                                 {"count", static_cast<int>(pack.patches.size())}});
        }

        auto patches = nlohmann::json::array();
        for (const auto& patch : selfsynth::engine::all_patches()) {
            nlohmann::json entry;
            entry["id"] = std::string(patch.id);
            entry["name"] = std::string(patch.name);
            entry["bank"] = std::string(patch.bank);
            entry["bpm"] = patch.bpm;
            entry["key"] = std::string(patch.key);

            auto layers = nlohmann::json::array();
            for (const auto part : selfsynth::engine::all_parts) {
                const auto& setup = patch.parts[static_cast<std::size_t>(
                    static_cast<int>(part))];
                const auto* primary = selfsynth::engine::find_sound(part, setup.sound_id);
                layers.push_back(
                    {{"soundId", std::string(setup.sound_id)},
                     {"label", primary != nullptr ? std::string(primary->label)
                                                  : std::string{}},
                     {"gain", 1.0},
                     {"pan", setup.pan},
                     {"transpose", 0},
                     {"detuneCents", 0.0},
                     {"part", std::string(selfsynth::engine::part_name(part))},
                     {"role", "primary"}});
                for (const auto& overlay : setup.layers) {
                    if (overlay.sound_id.empty()) continue;
                    const auto* sound =
                        selfsynth::engine::find_sound(part, overlay.sound_id);
                    layers.push_back(
                        {{"soundId", std::string(overlay.sound_id)},
                         {"label", sound != nullptr ? std::string(sound->label)
                                                    : std::string{}},
                         {"gain", overlay.gain},
                         {"pan", overlay.pan},
                         {"transpose", overlay.transpose},
                         {"detuneCents", overlay.detune_cents},
                         {"part", std::string(selfsynth::engine::part_name(part))},
                         {"role", "overlay"}});
                }
            }
            entry["layers"] = std::move(layers);
            patches.push_back(std::move(entry));
        }

        nlohmann::json data;
        data["id"] = std::string(activePack->id);
        data["name"] = std::string(activePack->name);
        data["version"] = std::string(activePack->version);
        data["license"] = std::string(activePack->license);
        data["activePatchId"] = std::string(currentPatchId);
        data["patches"] = std::move(patches);
        data["libraries"] = std::move(libraries);
        return nlohmann::json{{"type", "pack"}, {"data", std::move(data)}}.dump();
    }

    static std::filesystem::path dataDirectory() {
        if (const char* override = std::getenv("SELF_SYNTH_DATA_DIR")) {
            return std::filesystem::path(override);
        }
        if (const char* appdata = std::getenv("LOCALAPPDATA")) {
            return std::filesystem::path(appdata) / "SelfSynth";
        }
        return std::filesystem::temp_directory_path() / "SelfSynth";
    }

    // ---- Audio-thread step clock (port of PluginProcessor::advanceStep) ----
    void advanceStep() noexcept {
        stepInBar_ = (stepInBar_ + 1) % stepsPerBar_;
        if (stepInBar_ == 0) {
            barInProgression_ += 1;
            barsElapsed_.fetch_add(1, std::memory_order_relaxed);
            displayBar_.fetch_add(1, std::memory_order_relaxed);
            const auto index = activeSlot_.load(std::memory_order_acquire);
            const auto* progression = slots_[static_cast<std::size_t>(index)].get();
            if (progression != nullptr) {
                const auto bars = progression->progression.bars();
                if (bars > 0 && barInProgression_ >= bars) barInProgression_ = 0;
            }
            engine_.all_notes_off();
            rebuildArrangement();
            triggerArrangementStep(0);
            return;
        }
        triggerArrangementStep(stepInBar_);
    }

    static auto arrangementPartToEngine(selfsynth::music::ArrangementPart part) noexcept
        -> selfsynth::engine::PartId {
        switch (part) {
        case selfsynth::music::ArrangementPart::pad: return selfsynth::engine::PartId::pad;
        case selfsynth::music::ArrangementPart::keys: return selfsynth::engine::PartId::keys;
        case selfsynth::music::ArrangementPart::bass: return selfsynth::engine::PartId::bass;
        case selfsynth::music::ArrangementPart::lead: return selfsynth::engine::PartId::lead;
        case selfsynth::music::ArrangementPart::guitar: return selfsynth::engine::PartId::guitar;
        case selfsynth::music::ArrangementPart::strings: return selfsynth::engine::PartId::strings;
        }
        return selfsynth::engine::PartId::pad;
    }

    static auto drumVoiceToEngine(selfsynth::music::DrumVoice voice) noexcept -> selfsynth::engine::DrumType {
        switch (voice) {
        case selfsynth::music::DrumVoice::kick: return selfsynth::engine::DrumType::kick;
        case selfsynth::music::DrumVoice::snare: return selfsynth::engine::DrumType::snare;
        case selfsynth::music::DrumVoice::hat: return selfsynth::engine::DrumType::hat;
        case selfsynth::music::DrumVoice::clap: return selfsynth::engine::DrumType::clap;
        }
        return selfsynth::engine::DrumType::kick;
    }

    void triggerArrangementStep(int step) noexcept {
        for (const auto& hit : barArrangement_.notes()) {
            if (hit.step == step) {
                engine_.note_on(hit.midi, hit.velocity, arrangementPartToEngine(hit.part));
            }
        }
        for (const auto& hit : barArrangement_.drums()) {
            if (hit.step == step) scheduleDrum(drumVoiceToEngine(hit.voice), hit.velocity);
        }
    }

    void scheduleDrum(selfsynth::engine::DrumType drum, float velocity) noexcept {
        const auto nudgeSamples = static_cast<int>(nudgeMs_.load(std::memory_order_relaxed) *
                                                  sampleRate_ / 1000.0);
        if (nudgeSamples <= 0) {
            engine_.trigger(drum, velocity);
            return;
        }
        for (auto& pending : pendingDrums_) {
            if (pending.drum < 0) {
                pending = PendingDrum{static_cast<int>(drum), velocity, nudgeSamples};
                return;
            }
        }
        engine_.trigger(drum, velocity);
    }

    void servicePendingDrums(int frames) noexcept {
        for (auto& pending : pendingDrums_) {
            if (pending.drum < 0) continue;
            pending.remaining -= frames;
            if (pending.remaining <= 0) {
                engine_.trigger(static_cast<selfsynth::engine::DrumType>(pending.drum), pending.velocity);
                pending.drum = -1;
            }
        }
    }

    void rebuildArrangement() noexcept {
        barArrangement_.clear();
        const auto slotIndex = activeSlot_.load(std::memory_order_acquire);
        const auto* stored = slots_[static_cast<std::size_t>(slotIndex)].get();
        if (stored == nullptr) return;

        const auto& events = stored->progression.events();
        int runningBar = 0;
        for (std::size_t index = 0; index < events.size(); ++index) {
            const auto end = runningBar + events[index].bars;
            if (barInProgression_ >= runningBar && barInProgression_ < end) {
                selfsynth::music::Groove groove;
                groove.swing = swing_.load(std::memory_order_relaxed) > 0.45 ? 1 : 0;
                groove.push = push_.load(std::memory_order_relaxed) ? 1 : 0;
                groove.laid_back = laidBack_.load(std::memory_order_relaxed) ? 1 : 0;
                const auto* next = index + 1 < events.size() ? &events[index + 1] : nullptr;
                const auto key = stored->progression.key();
                barArrangement_ = selfsynth::music::arrange_bar(events[index], next, barInProgression_,
                                                     groove, &key);
                return;
            }
            runningBar = end;
        }
    }

    void publishProgression(const selfsynth::log::StoredProgression& progression) {
        slots_[static_cast<std::size_t>(writeSlot_)] =
            std::make_shared<selfsynth::log::StoredProgression>(progression);
        activeSlot_.store(writeSlot_, std::memory_order_release);
        writeSlot_ = (writeSlot_ + 1) % kProgressionSlots;
    }

    // ---- Command ring ------------------------------------------------------
    void pushCmd(CmdPacket packet) noexcept {
        const auto write = cmdWrite_.load(std::memory_order_relaxed);
        const auto next = (write + 1) % kCmdRingSize;
        if (next == cmdRead_.load(std::memory_order_acquire)) return;
        cmdRing_[write].store(packet, std::memory_order_relaxed);
        cmdWrite_.store(next, std::memory_order_release);
    }

    bool popCmd(CmdPacket& out) noexcept {
        const auto read = cmdRead_.load(std::memory_order_relaxed);
        if (read == cmdWrite_.load(std::memory_order_acquire)) return false;
        out = cmdRing_[read].load(std::memory_order_relaxed);
        cmdRead_.store((read + 1) % kCmdRingSize, std::memory_order_release);
        return true;
    }

    // ---- Macros (port of PluginProcessor::applyMacroParams) ----------------
    void applyMacroParams() noexcept {
        auto mv = [this](int index) -> double {
            return static_cast<double>(raw(kMacroBrightness + index));
        };
        const double brightness = mv(0);
        const double width = mv(1);
        const double character = mv(2);
        const double space = mv(3);
        const double motion = mv(4);
        const double drive = mv(5);
        const double depth = mv(6);
        const double tone = mv(7);

        engine_.set_style_tilt(selfsynth::engine::StyleTilt{brightness, width, character});
        engine_.set_reverb_mix(space);
        engine_.set_chorus_mix(0.05 + motion * 0.65);
        engine_.set_chorus_rate(0.15 + motion * 2.5);
        engine_.set_tape_drive(1.0 + drive * 2.5);
        engine_.set_tape_mix(0.05 + character * 0.5 + drive * 0.3);
        auto delay = engine_.delay_strip();
        delay.enabled = depth > 0.001;
        delay.mix = depth * 0.45;
        delay.feedback = 0.15 + depth * 0.55;
        engine_.set_delay_strip(delay);
        auto strip = engine_.master_strip();
        strip.low_db = (1.0 - tone) * 2.0 - 1.0;
        strip.high_db = (tone - 0.5) * 4.0;
        engine_.set_master_strip(strip);
    }

    void applyTasteToEngine() {
        engine_.set_style_tilt(selfsynth::engine::StyleTilt{sessionConfig_.taste.brightness,
                                                 sessionConfig_.taste.width,
                                                 sessionConfig_.taste.harmonic_colour});
        engine_.set_reverb_mix(0.22 + 0.28 * sessionConfig_.taste.width);
    }

    // Worker thread: analyses a reference and pulls this session's taste
    // towards it. Only the feature profile survives - the audio is dropped.
    void analyseReference(double rate, const std::vector<float>& left,
                          const std::vector<float>& right, const std::string& name,
                          const std::string& ingestId) {
        const auto window = static_cast<std::size_t>(std::max(1.0, rate) * 120.0);
        const auto frames = std::min(left.size(), window);
        const selfsynth::analysis::StereoAudio audio{
            static_cast<int>(rate),
            std::span<const float>{left.data(), frames},
            std::span<const float>{right.data(), frames}};

        const auto features = selfsynth::analysis::ReferenceAnalyzer{}.analyse(audio);
        if (!features.valid) {
            if (!ingestId.empty()) {
                postFrame(ingestJson(
                    ingestId, "failed",
                    "That file is too short to analyse - a few seconds at least."));
            } else {
                postFrame(
                    noticeJson("Reference import failed: the file is too short to analyse."));
            }
            return;
        }

        referenceProfile_.add(name, features, 1.0);
        // Each reference pulls the session further towards the profile's bias
        // without ever overshooting it: the first moves half the distance.
        const auto strength = 1.0 - std::pow(0.5, referenceProfile_.total_weight());
        sessionConfig_.taste = selfsynth::analysis::blend_towards_profile(
            sessionConfig_.taste, referenceProfile_, strength);
        feedbackMapper_.reset(sessionConfig_.taste);
        if (runner_.has_value()) runner_->set_taste(sessionConfig_.taste);
        applyTasteToEngine();

        const auto bpm = std::to_string(static_cast<int>(std::lround(features.tempo.bpm)));
        const auto key = features.key.label();
        if (!ingestId.empty()) {
            const auto references = referenceProfile_.entries().size();
            postFrame(ingestJson(ingestId, "analysed",
                                 bpm + " BPM - " + key + " - " + std::to_string(references) +
                                     (references == 1 ? " reference in the profile"
                                                      : " references in the profile")));
        } else {
            postFrame(noticeJson("Analysed " + name + " - " + bpm + " BPM, " + key +
                                 ". Taste moved towards it."));
        }
    }

    // ---- Session log -------------------------------------------------------
    void openSessionLog() {
        if (sessionLog_.has_value()) return;
        std::error_code error;
        const auto directory = dataDirectory();
        std::filesystem::create_directories(directory, error);
        sessionLog_ = selfsynth::log::SessionLog::open((directory / "sessions.db").string());
    }

    // ---- Worker (port of PluginProcessor::workerLoop) ----------------------
    void startWorker() {
        if (workerRunning_.load(std::memory_order_acquire)) return;
        workerRunning_.store(true, std::memory_order_release);
        worker_ = std::thread([this] { workerLoop(); });
    }

    void stopWorker() {
        workerRunning_.store(false, std::memory_order_release);
        if (worker_.joinable()) worker_.join();
    }

    void rebuildRunner() {
        runner_.reset();
        runner_.emplace(sessionConfig_, generator_, [this](const selfsynth::session::SessionEvent& event) {
            if (event.kind == selfsynth::session::SessionEventKind::handoff) {
                if (const auto* current = runner_->current(); current != nullptr) {
                    publishProgression(*current);
                }
            }
        });
        runner_->start();
        if (paused_.load(std::memory_order_relaxed)) runner_->pause();
        if (const auto* current = runner_->current(); current != nullptr) {
            publishProgression(*current);
        }
    }

    void rebuildRunnerFromRestore() {
        if (!pendingRestore_.has_value()) {
            rebuildRunner();
            return;
        }
        const auto record = *pendingRestore_;
        const auto ordinal = pendingRestoreOrdinal_;
        pendingRestore_.reset();
        pendingRestoreOrdinal_ = -1;

        runner_.reset();
        runner_.emplace(sessionConfig_, generator_, [this](const selfsynth::session::SessionEvent& event) {
            if (event.kind == selfsynth::session::SessionEventKind::handoff) {
                if (const auto* current = runner_->current(); current != nullptr) {
                    publishProgression(*current);
                }
            }
        });
        if (!runner_->restore(record, ordinal)) runner_->start();
        sessionRestored_.store(true, std::memory_order_release);
        if (paused_.load(std::memory_order_relaxed)) runner_->pause();
        if (const auto* current = runner_->current(); current != nullptr) {
            publishProgression(*current);
        }
    }

    void workerLoop() {
        {
            std::lock_guard<std::recursive_mutex> lock(stateMutex_);
            // A host may restore state before the first prepare; that session
            // is already live and must not be replaced by a fresh one.
            if (!sessionRestored_.exchange(false, std::memory_order_acq_rel)) {
                rebuildRunner();
            }
        }

        while (workerRunning_.load(std::memory_order_acquire)) {
            {
                std::lock_guard<std::recursive_mutex> lock(stateMutex_);

                if (restorePending_.exchange(false, std::memory_order_acq_rel)) {
                    rebuildRunnerFromRestore();
                } else if (restartPending_.exchange(false, std::memory_order_acq_rel)) {
                    rebuildRunner();
                }

                const auto patchIndex = pendingPatch_.exchange(-1, std::memory_order_acq_rel);
                if (patchIndex >= 0) {
                    const auto patches = selfsynth::engine::all_patches();
                    if (static_cast<std::size_t>(patchIndex) < patches.size()) {
                        const auto& patch = patches[static_cast<std::size_t>(patchIndex)];
                        engine_.apply_patch(patch);
                        sessionConfig_.key = parsePatchKey(patch.key);
                        sessionConfig_.tempo_bpm = static_cast<double>(patch.bpm);
                        tempoBpm_.store(sessionConfig_.tempo_bpm, std::memory_order_relaxed);
                        restartPending_.store(true, std::memory_order_release);
                    }
                }

                CmdPacket packet{};
                while (popCmd(packet)) {
                    if (!runner_.has_value()) continue;
                    switch (packet.kind) {
                    case Cmd::next:
                        (void)runner_->request_next();
                        break;
                    case Cmd::keep:
                        if (runner_->keep()) {
                            (void)feedbackMapper_.apply(selfsynth::taste::Button::keep, profile_);
                        }
                        break;
                    case Cmd::feedback:
                        if (static_cast<std::uint8_t>(packet.button) >= selfsynth::taste::button_count) break;
                        if (runner_->feedback(packet.button)) {
                            sessionConfig_.taste = feedbackMapper_.apply(packet.button, profile_);
                            if (packet.button == selfsynth::taste::Button::bop ||
                                packet.button == selfsynth::taste::Button::feel) {
                                swing_.store(std::clamp(0.5 + 0.35 * sessionConfig_.taste.swing,
                                                        0.0, 1.0),
                                             std::memory_order_relaxed);
                            }
                            runner_->set_taste(sessionConfig_.taste);
                            applyTasteToEngine();
                        }
                        break;
                    case Cmd::setSeed:
                        sessionConfig_.seed = packet.seed;
                        restartPending_.store(true, std::memory_order_release);
                        break;
                    case Cmd::setPaused:
                        paused_.store(packet.paused, std::memory_order_relaxed);
                        if (packet.paused) {
                            runner_->pause();
                        } else {
                            runner_->resume();
                        }
                        break;
                    case Cmd::portIn: {
                        const std::string source(packet.text.data());
                        if (!sessionLog_.has_value()) break;
                        if (source == sessionConfig_.id) break;
                        const auto saved = sessionLog_->load(source);
                        if (!saved.has_value()) break;
                        const auto blended = selfsynth::session::blend_taste(saved->taste,
                                                                  sessionConfig_.taste,
                                                                  packet.ratio);
                        sessionConfig_.taste = blended;
                        feedbackMapper_.reset(blended);
                        runner_->set_taste(blended);
                        applyTasteToEngine();
                        break;
                    }
                    case Cmd::regenerateBar: {
                        const auto* current = runner_->current();
                        if (current == nullptr) break;
                        std::size_t eventIndex = 0;
                        auto runningBar = 0;
                        auto found = false;
                        const auto& events = current->progression.events();
                        for (std::size_t index = 0; index < events.size(); ++index) {
                            if (packet.bar >= runningBar &&
                                packet.bar < runningBar + events[index].bars) {
                                eventIndex = index;
                                found = true;
                                break;
                            }
                            runningBar += events[index].bars;
                        }
                        if (!found) break;
                        auto harness = selfsynth::harness::Harness::universal();
                        selfsynth::session::RegenerateOptions options;
                        options.seed = current->seed ^ (0x9E3779B97F4A7C15ULL *
                                                        static_cast<std::uint64_t>(packet.bar + 1));
                        options.taste = sessionConfig_.taste;
                        const auto edited = selfsynth::session::regenerate_bar(
                            current->progression, eventIndex, generator_, harness, options, {});
                        if (edited.has_value()) (void)runner_->replace_current(*edited);
                        break;
                    }
                    case Cmd::importReference: {
                        std::string path;
                        {
                            std::lock_guard<std::recursive_mutex> ingestLock(stateMutex_);
                            path = std::move(pendingReferencePath_);
                            pendingReferencePath_.clear();
                        }
                        if (path.empty()) break;
                        const auto decoded = decodeWav(readFileBytes(path));
                        if (!decoded.has_value() || decoded->left.empty()) {
                            postFrame(noticeJson(
                                "Reference import failed: only PCM WAV references are supported."));
                            break;
                        }
                        analyseReference(decoded->sampleRate, decoded->left, decoded->right,
                                         std::filesystem::path(path).stem().string(), {});
                        break;
                    }
                    case Cmd::ingestSource: {
                        PendingIngest ingest;
                        {
                            std::lock_guard<std::recursive_mutex> ingestLock(stateMutex_);
                            ingest = std::move(pendingIngest_);
                            pendingIngest_ = PendingIngest{};
                        }
                        if (ingest.id.empty() || ingest.bytes.empty()) break;
                        const auto decoded = decodeWav(ingest.bytes);
                        ingest.bytes = {};
                        if (!decoded.has_value() || decoded->left.empty()) {
                            postFrame(ingestJson(ingest.id, "failed",
                                                 "Could not decode that file. WAV is supported."));
                            break;
                        }
                        analyseReference(decoded->sampleRate, decoded->left, decoded->right,
                                         ingest.name, ingest.id);
                        break;
                    }
                    }
                }

                const auto bars = barsElapsed_.exchange(0, std::memory_order_acq_rel);
                if (bars > 0 && runner_.has_value()) {
                    const auto seconds = static_cast<double>(bars) * runner_->bar_seconds();
                    (void)runner_->advance(seconds);
                }

                const auto now = std::chrono::steady_clock::now();
                if (sessionLog_.has_value() && runner_.has_value() &&
                    now - lastLogSave_ >= std::chrono::milliseconds(250)) {
                    lastLogSave_ = now;
                    (void)sessionLog_->save(runner_->to_record());
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    // ---- UI dispatch (port of BridgeDispatch.hpp) --------------------------
    static auto parsePart(const std::string& name) -> std::optional<selfsynth::engine::PartId> {
        return selfsynth::engine::parse_part(name);
    }

    static selfsynth::music::Key parsePatchKey(std::string_view text) {
        const auto space = text.find(' ');
        if (space == std::string_view::npos) {
            return selfsynth::music::Key{selfsynth::music::PitchClass::c, selfsynth::music::Mode::major};
        }
        const auto tonic = selfsynth::music::parse_pitch_class(text.substr(0, space));
        const auto modeText = text.substr(space + 1);
        auto mode = selfsynth::music::Mode::major;
        if (modeText == "minor" || modeText == "naturalMinor") {
            mode = selfsynth::music::Mode::naturalMinor;
        } else if (modeText == "dorian") {
            mode = selfsynth::music::Mode::dorian;
        } else if (modeText == "mixolydian") {
            mode = selfsynth::music::Mode::mixolydian;
        }
        return selfsynth::music::Key{tonic.value_or(selfsynth::music::PitchClass::c), mode};
    }

    static auto buttonForName(std::string_view name) -> std::optional<selfsynth::taste::Button> {
        static constexpr std::pair<std::string_view, selfsynth::taste::Button> kButtons[] = {
            {"mix", selfsynth::taste::Button::mix},     {"vibe", selfsynth::taste::Button::vibe},
            {"chords", selfsynth::taste::Button::chords}, {"bop", selfsynth::taste::Button::bop},
            {"feel", selfsynth::taste::Button::feel},   {"keep", selfsynth::taste::Button::keep},
        };
        for (const auto& [key, button] : kButtons) {
            if (key == name) return button;
        }
        return std::nullopt;
    }

    void dispatch(const nlohmann::json& message) {
        const auto type = message.value("type", std::string{});
        auto number = [&message](const char* key, double fallback) -> double {
            const auto it = message.find(key);
            return it != message.end() && it->is_number() ? it->get<double>() : fallback;
        };
        auto text = [&message](const char* key) -> std::string {
            const auto it = message.find(key);
            return it != message.end() && it->is_string() ? it->get<std::string>() : std::string{};
        };
        auto flag = [&message](const char* key, bool fallback) -> bool {
            const auto it = message.find(key);
            return it != message.end() && it->is_boolean() ? it->get<bool>() : fallback;
        };

        if (type == "next") {
            pushCmd(CmdPacket{Cmd::next, selfsynth::taste::Button::mix, 0, 0, 0.0, false, {}});
        } else if (type == "keep") {
            pushCmd(CmdPacket{Cmd::keep, selfsynth::taste::Button::mix, 0, 0, 0.0, false, {}});
        } else if (type == "feedback") {
            if (const auto button = buttonForName(text("button")); button.has_value()) {
                pushCmd(CmdPacket{Cmd::feedback, *button, 0, 0, 0.0, false, {}});
            }
        } else if (type == "pause") {
            const bool paused = flag("paused", false);
            paused_.store(paused, std::memory_order_relaxed);
            pushCmd(CmdPacket{Cmd::setPaused, selfsynth::taste::Button::mix, 0, 0, 0.0, paused, {}});
        } else if (type == "setParam") {
            if (text("name") == "seed") {
                const auto seed = static_cast<std::uint64_t>(
                    std::clamp(static_cast<int>(std::llround(number("value", 1.0))), 1, 999999));
                targets_[kSeed].store(static_cast<float>(seed), std::memory_order_relaxed);
                pushCmd(CmdPacket{Cmd::setSeed, selfsynth::taste::Button::mix, seed, 0, 0.0, false, {}});
            }
        } else if (type == "setPartGain") {
            if (const auto part = parsePart(text("part")); part.has_value()) {
                engine_.set_part_gain(*part, static_cast<float>(number("value", 0.8)));
            }
        } else if (type == "setPartPan") {
            if (const auto part = parsePart(text("part")); part.has_value()) {
                engine_.set_part_pan(*part, static_cast<float>(number("value", 0.0)));
            }
        } else if (type == "togglePartMute") {
            if (const auto part = parsePart(text("part")); part.has_value()) {
                const auto state = engine_.part_state(*part);
                engine_.set_part_muted(*part, !state.muted);
            }
        } else if (type == "togglePartSolo") {
            if (const auto part = parsePart(text("part")); part.has_value()) {
                const auto state = engine_.part_state(*part);
                engine_.set_part_solo(*part, !state.solo);
            }
        } else if (type == "setPartSound") {
            if (const auto part = parsePart(text("part")); part.has_value()) {
                engine_.set_part_sound(*part, text("id"));
                auditionRequest_.store(static_cast<int>(*part), std::memory_order_release);
            }
        } else if (type == "setPartDelaySend") {
            if (const auto part = parsePart(text("part")); part.has_value()) {
                engine_.set_part_delay_send(*part, static_cast<float>(number("value", 0.0)));
            }
        } else if (type == "setMasterGain") {
            engine_.set_master_gain(static_cast<float>(number("value", 1.0)));
        } else if (type == "setMacro") {
            setMacro(text("name"), number("value", 0.5));
        } else if (type == "setFeel") {
            swing_.store(std::clamp(number("swing", 0.55), 0.0, 1.0),
                         std::memory_order_relaxed);
            push_.store(flag("push", true), std::memory_order_relaxed);
            laidBack_.store(flag("laidBack", false), std::memory_order_relaxed);
            nudgeMs_.store(std::clamp(number("nudgeMs", 0.0), 0.0, 40.0),
                           std::memory_order_relaxed);
        } else if (type == "setEngine") {
            if (const auto mode = selfsynth::engine::parse_engine(text("engine")); mode.has_value()) {
                engine_.set_engine(*mode);
            }
        } else if (type == "audition") {
            if (const auto part = parsePart(text("part")); part.has_value()) {
                auditionRequest_.store(static_cast<int>(*part), std::memory_order_release);
            }
        } else if (type == "setModSlot") {
            selfsynth::engine::ModSlotOverride slot{};
            slot.source = std::clamp(static_cast<int>(number("src", 0)), 0, 4);
            slot.destination = std::clamp(static_cast<int>(number("dst", 0)), 0, 8);
            slot.amount = std::clamp(number("amt", 0.0), -1.0, 1.0);
            slot.enabled = flag("enabled", true);
            slot.locked = flag("locked", false);
            engine_.set_mod_slot(static_cast<int>(number("index", 0)), slot);
        } else if (type == "setLfoOverride") {
            selfsynth::engine::LfoOverride lfo{};
            lfo.rate_hz = std::clamp(number("rate", 1.0), 0.01, 20.0);
            lfo.shape = std::clamp(static_cast<int>(number("shape", 0)), 0, 2);
            lfo.depth = std::clamp(number("depth", 0.0), 0.0, 1.0);
            lfo.enabled = flag("enabled", true);
            lfo.locked = flag("locked", false);
            engine_.set_lfo_override(static_cast<int>(number("index", 0)), lfo);
        } else if (type == "setMasterStrip") {
            if (const auto it = message.find("patch"); it != message.end() && it->is_object()) {
                selfsynth::engine::fx::MasterStripParams strip = engine_.master_strip();
                strip.eq_enabled = it->value("eqEnabled", strip.eq_enabled);
                strip.low_db = it->value("lowDb", strip.low_db);
                strip.mid_db = it->value("midDb", strip.mid_db);
                strip.high_db = it->value("highDb", strip.high_db);
                strip.comp_enabled = it->value("compEnabled", strip.comp_enabled);
                strip.comp.threshold_db = it->value("thresholdDb", strip.comp.threshold_db);
                strip.comp.ratio = it->value("ratio", strip.comp.ratio);
                strip.comp.makeup_db = it->value("makeupDb", strip.comp.makeup_db);
                strip.limiter_enabled = it->value("limiterEnabled", strip.limiter_enabled);
                strip.limiter.ceiling_db = it->value("ceilingDb", strip.limiter.ceiling_db);
                engine_.set_master_strip(strip);
            }
        } else if (type == "loadPatch") {
            const auto id = text("id");
            const auto patches = selfsynth::engine::all_patches();
            for (std::size_t index = 0; index < patches.size(); ++index) {
                if (patches[index].id == id) {
                    engine_.apply_patch(patches[index]);
                    pendingPatch_.store(static_cast<int>(index), std::memory_order_release);
                    break;
                }
            }
        } else if (type == "regenerateBar") {
            pushCmd(CmdPacket{Cmd::regenerateBar, selfsynth::taste::Button::mix, 0, static_cast<int>(
                                 number("bar", 0)), 0.0, false, {}});
        } else if (type == "portIn") {
            CmdPacket packet{};
            packet.kind = Cmd::portIn;
            packet.ratio = std::clamp(number("ratio", 0.0), 0.0, 1.0);
            const auto id = text("id");
            const auto count = std::min(id.size(), packet.text.size() - 1);
            std::copy_n(id.begin(), count, packet.text.begin());
            pushCmd(packet);
        } else if (type == "requestMixer") {
            postFrame(mixerJson());
        } else if (type == "requestPack") {
            postFrame(packJson());
        } else if (type == "requestVisual") {
            postFrame(visualJson());
        } else if (type == "requestSnapshot") {
            // The snapshot is the default answer; nothing to queue.
        } else if (type == "uploadOneShot") {
            uploadOneShot(text("drum"), text("name"), text("data"));
        } else if (type == "importReference") {
            {
                std::lock_guard<std::recursive_mutex> lock(stateMutex_);
                pendingReferencePath_ = text("path");
            }
            pushCmd(CmdPacket{Cmd::importReference, selfsynth::taste::Button::mix, 0, 0, 0.0,
                              false, {}});
        } else if (type == "ingestSource") {
            ingestSource(text("id"), text("name"), text("data"));
        }
    }

    // ---- One-shot upload (message thread; port of the editor path) ---------
    void uploadOneShot(const std::string& drumName, const std::string& name,
                       const std::string& data) {
        const auto bytes = decodeBase64(data);
        if (bytes.empty()) {
            postFrame(noticeJson("The file is empty or not base64."));
            return;
        }
        const auto decoded = decodeWav(bytes);
        if (!decoded.has_value()) {
            postFrame(noticeJson("Not a supported WAV (PCM 16/24/32 or float 32)."));
            return;
        }

        if (drumName == "bass") {
            engine_.load_bass_sample(
                std::span<const float>(decoded->mono.data(), decoded->mono.size()), 36.0);
            engine_.set_part_sound(selfsynth::engine::PartId::bass, "bass_oneshot");
            postFrame(noticeJson("Loaded " + name + " into Bass One-Shot"));
            return;
        }

        const auto drum = drumTypeForName(drumName);
        if (!drum.has_value()) {
            postFrame(noticeJson("Unknown drum: " + drumName));
            return;
        }
        engine_.load_drum_sample(*drum, decoded->mono, decoded->sampleRate);
        if (engine_.drum_sample_frames(*drum) <= 0) {
            postFrame(noticeJson("The one-shot was too short to load."));
            return;
        }
        postFrame(noticeJson("Loaded " + name + " into " + drumName));
    }

    // ---- Reference ingest (bytes decoded here, analysed by the worker) -----
    void ingestSource(const std::string& id, const std::string& name,
                      const std::string& data) {
        if (id.empty()) return;
        auto bytes = decodeBase64(data);
        if (bytes.empty()) {
            postFrame(ingestJson(id, "failed", "That file arrived empty."));
            return;
        }
        if (bytes.size() > 48U * 1024U * 1024U) {
            postFrame(ingestJson(id, "failed", "Too large - keep references under 48 MB."));
            return;
        }
        {
            std::lock_guard<std::recursive_mutex> lock(stateMutex_);
            pendingIngest_.id = id;
            pendingIngest_.name = name.empty() ? id : name;
            pendingIngest_.bytes = std::move(bytes);
        }
        pushCmd(CmdPacket{Cmd::ingestSource, selfsynth::taste::Button::mix, 0, 0, 0.0, false, {}});
        postFrame(ingestJson(id, "analysing", "Analysing locally..."));
    }

    void setMacro(const std::string& name, double value) {
        const int index = [&] {
            if (name == "brightness") return 0;
            if (name == "width") return 1;
            if (name == "character") return 2;
            if (name == "space") return 3;
            if (name == "motion") return 4;
            if (name == "drive") return 5;
            if (name == "depth") return 6;
            if (name == "tone") return 7;
            return -1;
        }();
        if (index < 0) return;
        targets_[static_cast<std::size_t>(kMacroBrightness + index)].store(
            static_cast<float>(std::clamp(value, 0.0, 1.0)), std::memory_order_relaxed);
        applyMacroParams();
    }

    // ---- Protocol JSON -----------------------------------------------------
    std::string snapshotJson() const {
        std::lock_guard<std::recursive_mutex> lock(stateMutex_);
        nlohmann::json data;
        data["version"] = 1;
        data["bar"] = displayBar_.load(std::memory_order_relaxed);
        data["bpm"] = sessionConfig_.tempo_bpm;
        data["paused"] = paused_.load(std::memory_order_relaxed);
        data["seed"] = sessionConfig_.seed;

        if (runner_.has_value()) {
            const auto record = runner_->to_record();
            data["sessionId"] = record.id;
            data["key"] = std::string(selfsynth::music::pitch_class_name(record.key.tonic()));
            switch (runner_->state()) {
            case selfsynth::session::RunnerState::idle: data["state"] = "idle"; break;
            case selfsynth::session::RunnerState::running: data["state"] = "running"; break;
            case selfsynth::session::RunnerState::paused: data["state"] = "paused"; break;
            case selfsynth::session::RunnerState::stopped: data["state"] = "stopped"; break;
            }
            data["upcomingOrdinal"] = runner_->bar();

            if (const auto* current = runner_->current(); current != nullptr) {
                auto& progression = data["progression"];
                progression["ordinal"] = current->ordinal;
                progression["kept"] = current->kept;
                progression["pinned"] = current->pinned;
                progression["bars"] = current->progression.bars();
                auto chords = nlohmann::json::array();
                int bar = 0;
                for (const auto& event : current->progression.events()) {
                    chords.push_back({{"bar", bar},
                                      {"root", std::string(selfsynth::music::pitch_class_name(
                                                   event.chord.root()))},
                                      {"quality", std::string(selfsynth::music::chord_quality_suffix(
                                                        event.chord.quality()))},
                                      {"duration", event.bars}});
                    bar += event.bars;
                }
                progression["chords"] = std::move(chords);
            }

            auto tasteJson = nlohmann::json::object();
            tasteJson["harmonicColour"] = record.taste.harmonic_colour;
            tasteJson["rootMotion"] = record.taste.root_motion;
            tasteJson["chordDensity"] = record.taste.chord_density;
            tasteJson["keyLift"] = record.taste.key_lift;
            tasteJson["swing"] = record.taste.swing;
            tasteJson["brightness"] = record.taste.brightness;
            tasteJson["width"] = record.taste.width;
            tasteJson["temperature"] = record.taste.temperature;
            data["taste"] = std::move(tasteJson);

            auto sessionIds = nlohmann::json::array();
            for (const auto& stored : record.progressions) {
                char id[16];
                std::snprintf(id, sizeof(id), "#%03d", stored.ordinal);
                sessionIds.push_back(id);
            }
            data["sessionIds"] = std::move(sessionIds);

            auto logIds = nlohmann::json::array();
            if (sessionLog_.has_value()) {
                for (const auto& id : sessionLog_->list_ids()) logIds.push_back(id);
            }
            data["logIds"] = std::move(logIds);
        }

        nlohmann::json message;
        message["type"] = "snapshot";
        message["data"] = std::move(data);
        return message.dump();
    }

    std::string mixerJson() const {
        nlohmann::json tracks = nlohmann::json::array();
        for (const auto part : selfsynth::engine::all_parts) {
            const auto state = engine_.part_state(part);
            std::string name(selfsynth::engine::part_name(part));
            if (!name.empty()) name[0] = static_cast<char>(std::toupper(name[0]));
            nlohmann::json track;
            track["id"] = std::string(selfsynth::engine::part_name(part));
            track["name"] = name;
            track["soundId"] = state.sound_id;
            track["gain"] = state.gain;
            track["pan"] = state.pan;
            track["muted"] = state.muted;
            track["soloed"] = state.solo;
            track["delaySend"] = state.delay_send;

            auto sounds = nlohmann::json::array();
            for (const auto& sound : selfsynth::engine::part_sounds(part)) {
                sounds.push_back(
                    {{"id", std::string(sound.id)}, {"label", std::string(sound.label)}});
            }
            track["sounds"] = std::move(sounds);
            tracks.push_back(std::move(track));
        }

        nlohmann::json root;
        root["tracks"] = std::move(tracks);
        root["masterGain"] = engine_.master_gain();
        root["masterPeak"] = engine_.master_peak();
        root["masterRms"] = engine_.master_rms();
        root["engine"] = std::string(selfsynth::engine::engine_name(engine_.engine_mode()));

        const auto strip = engine_.master_strip();
        nlohmann::json master;
        master["eqEnabled"] = strip.eq_enabled;
        master["lowDb"] = strip.low_db;
        master["midDb"] = strip.mid_db;
        master["highDb"] = strip.high_db;
        master["compEnabled"] = strip.comp_enabled;
        master["thresholdDb"] = strip.comp.threshold_db;
        master["ratio"] = strip.comp.ratio;
        master["makeupDb"] = strip.comp.makeup_db;
        master["limiterEnabled"] = strip.limiter_enabled;
        master["ceilingDb"] = strip.limiter.ceiling_db;
        master["reductionDb"] = engine_.master_strip_reduction();
        master["limiterReductionDb"] = engine_.limiter_reduction();
        root["masterStrip"] = std::move(master);

        nlohmann::json message;
        message["type"] = "mixer";
        message["data"] = std::move(root);
        return message.dump();
    }

    // ---- State JSON (port of getStateInformation / setStateInformation) ----
    std::string stateJson() const {
        std::lock_guard<std::recursive_mutex> lock(stateMutex_);
        nlohmann::json root;
        root["version"] = 2;
        root["seed"] = sessionConfig_.seed;
        root["tempo"] = sessionConfig_.tempo_bpm;
        root["paused"] = paused_.load(std::memory_order_relaxed);

        if (runner_.has_value()) {
            auto record = runner_->to_record();
            const auto* current = runner_->current();
            const int currentOrdinal = current != nullptr ? current->ordinal : -1;
            // Only the played history is state: the lookahead pool is
            // regenerated deterministically from the seed on restore, so saving
            // it would grow the pool on every restore and the chunk would never
            // round-trip.
            if (currentOrdinal >= 0) {
                record.progressions.erase(
                    std::remove_if(record.progressions.begin(), record.progressions.end(),
                                   [currentOrdinal](const selfsynth::log::StoredProgression& stored) {
                                       return stored.ordinal > currentOrdinal;
                                   }),
                    record.progressions.end());
            }
            root["session"] = nlohmann::json::parse(selfsynth::log::to_json(record));
            root["currentOrdinal"] = currentOrdinal;
        }

        root["feel"] = {{"swing", swing_.load(std::memory_order_relaxed)},
                        {"push", push_.load(std::memory_order_relaxed)},
                        {"laidBack", laidBack_.load(std::memory_order_relaxed)},
                        {"nudgeMs", nudgeMs_.load(std::memory_order_relaxed)}};

        nlohmann::json engineState;
        engineState["mode"] = std::string(selfsynth::engine::engine_name(engine_.engine_mode()));
        engineState["patchId"] = engine_.active_patch_id();
        engineState["masterGain"] = static_cast<float>(engine_.master_gain());
        const auto tilt = engine_.style_tilt();
        engineState["tilt"] = {{"brightness", tilt.brightness},
                               {"width", tilt.width},
                               {"character", tilt.character}};

        auto fx = engine_.fx();
        engineState["fx"] = {
            {"enabled", fx.enabled},       {"chorusMix", fx.chorus_mix},
            {"chorusRate", fx.chorus_rate}, {"tapeMix", fx.tape_mix},
            {"tapeDrive", fx.tape_drive},   {"crusher", fx.crusher},
            {"crusherBits", fx.crusher_bits}, {"crusherHold", fx.crusher_hold},
            {"hiss", fx.hiss},             {"hum", fx.hum},
            {"reverbMix", fx.reverb_mix},   {"reverbSize", fx.reverb_size},
            {"reverbDamping", fx.reverb_damping}, {"flangerMix", fx.flanger_mix},
            {"flangerRate", fx.flanger_rate}, {"flangerDepth", fx.flanger_depth},
            {"flangerFeedback", fx.flanger_feedback}, {"phaserMix", fx.phaser_mix},
            {"phaserRate", fx.phaser_rate}, {"phaserDepth", fx.phaser_depth},
            {"phaserFeedback", fx.phaser_feedback}, {"width", fx.width}};

        const auto strip = engine_.master_strip();
        engineState["masterStrip"] = {
            {"eqEnabled", strip.eq_enabled},   {"lowDb", strip.low_db},
            {"midDb", strip.mid_db},           {"highDb", strip.high_db},
            {"compEnabled", strip.comp_enabled}, {"thresholdDb", strip.comp.threshold_db},
            {"ratio", strip.comp.ratio},       {"makeupDb", strip.comp.makeup_db},
            {"limiterEnabled", strip.limiter_enabled}, {"ceilingDb", strip.limiter.ceiling_db}};

        const auto delay = engine_.delay_strip();
        engineState["delay"] = {{"enabled", delay.enabled}, {"timeMs", delay.time_ms},
                                {"feedback", delay.feedback}, {"mix", delay.mix},
                                {"toneHz", delay.tone_hz},     {"pingPong", delay.ping_pong}};

        auto parts = nlohmann::json::array();
        for (const auto part : selfsynth::engine::all_parts) {
            const auto state = engine_.part_state(part);
            nlohmann::json partJson;
            partJson["id"] = std::string(selfsynth::engine::part_name(part));
            partJson["soundId"] = state.sound_id;
            // The engine's setters take float, so save the float-rounded value:
            // a load -> save cycle must be idempotent.
            partJson["gain"] = static_cast<float>(state.gain);
            partJson["pan"] = static_cast<float>(state.pan);
            partJson["muted"] = state.muted;
            partJson["solo"] = state.solo;
            partJson["delaySend"] = static_cast<float>(state.delay_send);
            auto layers = nlohmann::json::array();
            const auto stack = engine_.part_layers(part);
            const auto layerCount =
                std::clamp(stack.count, 1, selfsynth::engine::max_layers_per_part);
            for (int layer = 0; layer < layerCount; ++layer) {
                const auto& spec = stack.layers[static_cast<std::size_t>(layer)];
                layers.push_back({{"soundId", std::string(spec.sound_id)},
                                  {"gain", spec.gain},
                                  {"pan", spec.pan},
                                  {"transpose", spec.transpose},
                                  {"detuneCents", spec.detune_cents}});
            }
            partJson["layers"] = std::move(layers);
            parts.push_back(std::move(partJson));
        }
        engineState["parts"] = std::move(parts);
        engineState["macros"] = nlohmann::json::array();
        for (int i = 0; i < kMacroCount; ++i) {
            engineState["macros"].push_back(raw(kMacroBrightness + i));
        }
        root["engine"] = std::move(engineState);

        auto profileEntries = nlohmann::json::array();
        for (const auto& entry : profile_.entries()) {
            profileEntries.push_back(
                {{"weight", entry.weight},
                 {"bias", {{"harmonicColour", entry.bias.harmonic_colour},
                           {"rootMotion", entry.bias.root_motion},
                           {"chordDensity", entry.bias.chord_density},
                           {"keyLift", entry.bias.key_lift},
                           {"swing", entry.bias.swing},
                           {"brightness", entry.bias.brightness},
                           {"width", entry.bias.width},
                           {"temperature", entry.bias.temperature}}}});
        }
        root["profile"] = std::move(profileEntries);
        return root.dump();
    }

    bool applyStateJson(std::string_view text) {
        const auto parsed = nlohmann::json::parse(text, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) return false;
        const int stateVersion = parsed.value("version", 1);
        if (stateVersion < 1 || stateVersion > 2) return false;

        std::lock_guard<std::recursive_mutex> lock(stateMutex_);

        if (const auto it = parsed.find("seed"); it != parsed.end() && it->is_number()) {
            const auto seed = static_cast<std::uint64_t>(it->get<std::int64_t>());
            sessionConfig_.seed = seed;
            targets_[kSeed].store(static_cast<float>(std::clamp<std::int64_t>(
                                      static_cast<std::int64_t>(seed), 1, 999999)),
                                  std::memory_order_relaxed);
        }

        std::optional<selfsynth::log::SessionRecord> record;
        if (const auto it = parsed.find("session"); it != parsed.end() && it->is_object()) {
            record = selfsynth::log::from_json(it->dump());
        }
        if (record.has_value()) {
            if (!record->id.empty()) sessionConfig_.id = record->id;
            sessionConfig_.seed = record->seed;
            sessionConfig_.key = record->key;
            sessionConfig_.taste = record->taste;
            feedbackMapper_.reset(record->taste);
            pendingRestore_ = *record;
            pendingRestoreOrdinal_ = parsed.value("currentOrdinal", -1);
            // OPK runs loadState on the message thread with audio suspended,
            // so the session is restored right here: a host that saves the
            // state back immediately must see exactly what it set.
            rebuildRunnerFromRestore();
        } else {
            restartPending_.store(true, std::memory_order_release);
        }

        if (const auto it = parsed.find("tempo"); it != parsed.end() && it->is_number()) {
            sessionConfig_.tempo_bpm = std::clamp(it->get<double>(), 20.0, 300.0);
            tempoBpm_.store(sessionConfig_.tempo_bpm, std::memory_order_relaxed);
        }
        if (const auto it = parsed.find("paused"); it != parsed.end() && it->is_boolean()) {
            paused_.store(it->get<bool>(), std::memory_order_relaxed);
        }

        if (const auto it = parsed.find("feel"); it != parsed.end() && it->is_object()) {
            swing_.store(std::clamp(it->value("swing", 0.55), 0.0, 1.0),
                         std::memory_order_relaxed);
            push_.store(it->value("push", true), std::memory_order_relaxed);
            laidBack_.store(it->value("laidBack", false), std::memory_order_relaxed);
            nudgeMs_.store(std::clamp(it->value("nudgeMs", 0.0), 0.0, 40.0),
                           std::memory_order_relaxed);
        }

        if (const auto it = parsed.find("profile"); it != parsed.end() && it->is_array()) {
            std::vector<selfsynth::taste::ProfileEntry> restored;
            for (const auto& entryVar : *it) {
                selfsynth::taste::ProfileEntry entry;
                entry.weight = entryVar.value("weight", 1);
                if (const auto biasIt = entryVar.find("bias");
                    biasIt != entryVar.end() && biasIt->is_object()) {
                    entry.bias.harmonic_colour = biasIt->value("harmonicColour", 0.0);
                    entry.bias.root_motion = biasIt->value("rootMotion", 0.0);
                    entry.bias.chord_density = biasIt->value("chordDensity", 0.0);
                    entry.bias.key_lift = biasIt->value("keyLift", 0.0);
                    entry.bias.swing = biasIt->value("swing", 0.0);
                    entry.bias.brightness = biasIt->value("brightness", 0.0);
                    entry.bias.width = biasIt->value("width", 0.0);
                    entry.bias.temperature = biasIt->value("temperature", 0.0);
                }
                if (entry.weight > 0) restored.push_back(entry);
            }
            profile_.set_entries(std::move(restored));
        }

        if (const auto it = parsed.find("engine"); it != parsed.end() && it->is_object()) {
            const auto& engineVar = *it;
            if (const auto patchIt = engineVar.find("patchId");
                patchIt != engineVar.end() && patchIt->is_string()) {
                const auto patchId = patchIt->get<std::string>();
                for (const auto& patch : selfsynth::engine::all_patches()) {
                    if (patch.id == patchId) {
                        engine_.apply_patch(patch);
                        break;
                    }
                }
            }
            if (const auto modeIt = engineVar.find("mode");
                modeIt != engineVar.end() && modeIt->is_string()) {
                if (const auto mode = selfsynth::engine::parse_engine(modeIt->get<std::string>());
                    mode.has_value()) {
                    engine_.set_engine(*mode);
                }
            }
            if (const auto gainIt = engineVar.find("masterGain");
                gainIt != engineVar.end() && gainIt->is_number()) {
                engine_.set_master_gain(static_cast<float>(gainIt->get<double>()));
            }
            if (const auto tiltIt = engineVar.find("tilt");
                tiltIt != engineVar.end() && tiltIt->is_object()) {
                selfsynth::engine::StyleTilt tilt;
                tilt.brightness = tiltIt->value("brightness", tilt.brightness);
                tilt.width = tiltIt->value("width", tilt.width);
                tilt.character = tiltIt->value("character", tilt.character);
                engine_.set_style_tilt(tilt);
            }
            if (const auto macrosIt = engineVar.find("macros");
                macrosIt != engineVar.end() && macrosIt->is_array()) {
                for (int i = 0; i < std::min<int>(kMacroCount, static_cast<int>(macrosIt->size()));
                     ++i) {
                    targets_[static_cast<std::size_t>(kMacroBrightness + i)].store(
                        static_cast<float>(std::clamp((*macrosIt)[static_cast<std::size_t>(i)]
                                                         .get<double>(),
                                                     0.0, 1.0)),
                        std::memory_order_relaxed);
                }
            }

            // Parts: sound, layer stack, mix and delay send.
            if (const auto partsIt = engineVar.find("parts");
                partsIt != engineVar.end() && partsIt->is_array()) {
                for (const auto& partVar : *partsIt) {
                    const auto part =
                        selfsynth::engine::parse_part(partVar.value("id", std::string{}));
                    if (!part.has_value()) continue;

                    const auto primary = partVar.value("soundId", std::string{});
                    if (!primary.empty()) engine_.set_part_sound(*part, primary);

                    const auto current = engine_.part_layers(*part);
                    selfsynth::engine::PartLayerSet stack{};
                    int count = 0;
                    if (const auto layersIt = partVar.find("layers");
                        layersIt != partVar.end() && layersIt->is_array()) {
                        for (const auto& layerVar : *layersIt) {
                            if (count >= selfsynth::engine::max_layers_per_part) break;
                            auto& spec = stack.layers[static_cast<std::size_t>(count)];
                            const auto id = layerVar.value("soundId", std::string{});
                            if (const auto* sound = selfsynth::engine::find_sound(*part, id);
                                sound != nullptr) {
                                spec.tone = sound->tone;
                                spec.sound_id = sound->id;
                            } else {
                                spec.tone = current.layers[static_cast<std::size_t>(count)].tone;
                            }
                            spec.gain = layerVar.value("gain", 1.0);
                            spec.pan = layerVar.value("pan", 0.0);
                            spec.transpose = layerVar.value("transpose", 0);
                            spec.detune_cents = layerVar.value("detuneCents", 0.0);
                            spec.enabled = true;
                            ++count;
                        }
                    }
                    if (count > 0) {
                        stack.count = count;
                        engine_.set_part_layers(*part, stack);
                    }
                    engine_.set_part_gain(*part, static_cast<float>(partVar.value("gain", 0.8)));
                    engine_.set_part_pan(*part, static_cast<float>(partVar.value("pan", 0.0)));
                    engine_.set_part_muted(*part, partVar.value("muted", false));
                    engine_.set_part_solo(*part, partVar.value("solo", false));
                    engine_.set_part_delay_send(
                        *part, static_cast<float>(partVar.value("delaySend", 0.0)));
                }
            }

            // The rack, master strip, delay return and mod overrides are part
            // of the saved sound, so they restore too.
            if (const auto fxIt = engineVar.find("fx"); fxIt != engineVar.end() && fxIt->is_object()) {
                auto fx = engine_.fx();
                fx.enabled = fxIt->value("enabled", fx.enabled);
                fx.chorus_mix = fxIt->value("chorusMix", fx.chorus_mix);
                fx.chorus_rate = fxIt->value("chorusRate", fx.chorus_rate);
                fx.tape_mix = fxIt->value("tapeMix", fx.tape_mix);
                fx.tape_drive = fxIt->value("tapeDrive", fx.tape_drive);
                fx.crusher = fxIt->value("crusher", fx.crusher);
                fx.crusher_bits = fxIt->value("crusherBits", fx.crusher_bits);
                fx.crusher_hold = fxIt->value("crusherHold", fx.crusher_hold);
                fx.hiss = fxIt->value("hiss", fx.hiss);
                fx.hum = fxIt->value("hum", fx.hum);
                fx.reverb_mix = fxIt->value("reverbMix", fx.reverb_mix);
                fx.reverb_size = fxIt->value("reverbSize", fx.reverb_size);
                fx.reverb_damping = fxIt->value("reverbDamping", fx.reverb_damping);
                fx.flanger_mix = fxIt->value("flangerMix", fx.flanger_mix);
                fx.flanger_rate = fxIt->value("flangerRate", fx.flanger_rate);
                fx.flanger_depth = fxIt->value("flangerDepth", fx.flanger_depth);
                fx.flanger_feedback = fxIt->value("flangerFeedback", fx.flanger_feedback);
                fx.phaser_mix = fxIt->value("phaserMix", fx.phaser_mix);
                fx.phaser_rate = fxIt->value("phaserRate", fx.phaser_rate);
                fx.phaser_depth = fxIt->value("phaserDepth", fx.phaser_depth);
                fx.phaser_feedback = fxIt->value("phaserFeedback", fx.phaser_feedback);
                fx.width = fxIt->value("width", fx.width);
                engine_.set_fx(fx);
            }
            if (const auto stripIt = engineVar.find("masterStrip");
                stripIt != engineVar.end() && stripIt->is_object()) {
                auto strip = engine_.master_strip();
                strip.eq_enabled = stripIt->value("eqEnabled", strip.eq_enabled);
                strip.low_db = stripIt->value("lowDb", strip.low_db);
                strip.mid_db = stripIt->value("midDb", strip.mid_db);
                strip.high_db = stripIt->value("highDb", strip.high_db);
                strip.comp_enabled = stripIt->value("compEnabled", strip.comp_enabled);
                strip.comp.threshold_db = stripIt->value("thresholdDb", strip.comp.threshold_db);
                strip.comp.ratio = stripIt->value("ratio", strip.comp.ratio);
                strip.comp.makeup_db = stripIt->value("makeupDb", strip.comp.makeup_db);
                strip.limiter_enabled = stripIt->value("limiterEnabled", strip.limiter_enabled);
                strip.limiter.ceiling_db = stripIt->value("ceilingDb", strip.limiter.ceiling_db);
                engine_.set_master_strip(strip);
            }
            if (const auto delayIt = engineVar.find("delay");
                delayIt != engineVar.end() && delayIt->is_object()) {
                auto delay = engine_.delay_strip();
                delay.enabled = delayIt->value("enabled", delay.enabled);
                delay.time_ms = delayIt->value("timeMs", delay.time_ms);
                delay.feedback = delayIt->value("feedback", delay.feedback);
                delay.mix = delayIt->value("mix", delay.mix);
                delay.tone_hz = delayIt->value("toneHz", delay.tone_hz);
                delay.ping_pong = delayIt->value("pingPong", delay.ping_pong);
                engine_.set_delay_strip(delay);
            }
        }
        applyMacroParams();
        return true;
    }

    // ---- Members -----------------------------------------------------------
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    std::array<std::atomic<float>, kNumParams> targets_{};

    selfsynth::engine::Engine engine_{selfsynth::engine::EngineConfig{selfsynth::engine::default_sample_rate, 24, 1}};
    selfsynth::generator::FunctionalHarmonyModel model_{};
    selfsynth::generator::Generator generator_;
    selfsynth::taste::Profile profile_;
    selfsynth::taste::FeedbackMapper feedbackMapper_;
    std::optional<selfsynth::session::SessionRunner> runner_;
    selfsynth::session::SessionConfig sessionConfig_;
    mutable std::recursive_mutex stateMutex_;
    std::optional<selfsynth::log::SessionLog> sessionLog_;
    std::optional<selfsynth::log::SessionRecord> pendingRestore_;
    int pendingRestoreOrdinal_{-1};
    std::atomic<bool> restorePending_{false};
    std::atomic<bool> restartPending_{false};
    std::atomic<bool> sessionRestored_{false};
    std::atomic<int> pendingPatch_{-1};

    // Reference ingest: feature profile only, the audio is dropped after
    // analysis (privacy rule). Guarded by stateMutex_ like the session.
    selfsynth::analysis::InspirationProfile referenceProfile_{};
    std::string pendingReferencePath_{};
    struct PendingIngest {
        std::string id{};
        std::string name{};
        std::vector<std::uint8_t> bytes{};
    };
    PendingIngest pendingIngest_{};

    // Worker -> UI frames under the pull bridge.
    mutable std::mutex frameMutex_;
    std::string pendingFrame_;

    std::atomic<double> tempoBpm_{112.0};
    std::atomic<bool> paused_{false};
    std::atomic<double> swing_{0.55};
    std::atomic<bool> push_{true};
    std::atomic<bool> laidBack_{false};
    std::atomic<double> nudgeMs_{0.0};

    double sampleRate_ = selfsynth::engine::default_sample_rate;
    double samplesPerStep_ = 6000.0;
    double samplesUntilStep_ = 0.0;
    int stepInBar_ = 0;
    int stepsPerBar_ = 16;
    int barInProgression_ = 0;
    selfsynth::music::BarArrangement barArrangement_{};
    std::vector<float> monoScratch_;

    struct PendingDrum {
        int drum{-1};
        float velocity{0.0F};
        int remaining{0};
    };
    std::array<PendingDrum, 16> pendingDrums_{};
    std::atomic<int> auditionRequest_{-1};
    selfsynth::engine::PartId auditionPart_{selfsynth::engine::PartId::pad};
    std::array<int, 4> auditionNotes_{};
    int auditionNoteCount_{0};
    int auditionRemaining_{0};

    std::array<std::shared_ptr<selfsynth::log::StoredProgression>, kProgressionSlots> slots_{};
    std::atomic<int> activeSlot_{0};
    int writeSlot_{1};
    std::atomic<int> displayBar_{0};
    std::atomic<int> barsElapsed_{0};
    std::atomic<int> activeVoices_{0};

    std::atomic<CmdPacket> cmdRing_[kCmdRingSize]{};
    std::atomic<int> cmdWrite_{0};
    std::atomic<int> cmdRead_{0};

    std::thread worker_;
    std::atomic<bool> workerRunning_{false};
    std::chrono::steady_clock::time_point lastLogSave_{};

    Scope scope_;
};

} // namespace opk::plugins
