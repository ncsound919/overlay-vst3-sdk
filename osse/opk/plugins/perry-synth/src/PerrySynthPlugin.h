#pragma once

// Perry Synth on OPK - a polyphonic subtractive synthesizer with a multimode
// transistor-ladder filter, a vinyl/tape character section and an arp/FX rack,
// ported from the JUCE plugin at E:\VST PLUGINS\Perry Synth.
//
// The complete DSP (oscillators, ladder filter, envelopes, LFO, vinyl wow/
// flutter, saturation, one-shot sampler, arpeggiator and FX rack) lives
// framework-free under src/perry. This class is the OPK shell: parameter
// registry, host events, state and meters.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"

#include "perry/AnalogCore.hpp"
#include "perry/Dsp.h"
#include "perry/WavLoad.h"

namespace opk::plugins {

class PerrySynthPlugin final : public Plugin {
  public:
    // Parameter order is the order in plugins/perry-synth/params.json, which is
    // generated from perry::kParamMeta - the two enums stay index-identical.
    static constexpr int kNumParams = perry::pNumParams;

    PerrySynthPlugin() noexcept {
        static_assert(opk::generated::kPerrySynthParams.size() ==
                          static_cast<std::size_t>(kNumParams),
                      "params.json and the DSP parameter table are out of sync");
        opk::generated::registerPerrySynthParams(params_);
        opk::generated::registerPerrySynthMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        dsp_.prepare(kDefaultSampleRate);
        syncDspParams();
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

    // Exposed for the host-free test suite (never used on the audio thread).
    perry::PerryDSP& dsp() noexcept { return dsp_; }

    // ------------------------------------------------------------------ setup
    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        dsp_.drainRetiredSamples();
        dsp_.prepare(sampleRate_);
        syncDspParams();
        resetMeters();
        lastHostPitchBend_ = target(perry::pPitchBend);
        lastHostModWheel_ = target(perry::pModWheel);
        midiPitchBend_ = lastHostPitchBend_;
        midiModWheel_ = lastHostModWheel_;
    }

    void reset() override {
        dsp_.drainRetiredSamples();
        dsp_.reset();
        syncDspParams();
        scope_.clear();
        resetMeters();
        lastHostPitchBend_ = target(perry::pPitchBend);
        lastHostModWheel_ = target(perry::pModWheel);
        midiPitchBend_ = lastHostPitchBend_;
        midiModWheel_ = lastHostModWheel_;
    }

    int latencySamples() const override { return 0; }

    // -------------------------------------------------------------- processing
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid() || audio.channels[0] == nullptr) return;

        // 1. Parameter events first (block-level values, like the original
        //    processor's per-block parameter sync).
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        syncDspParams();

        // 2. Host transport: tempo and PPQ drive the LFO, arp and FX sequencer.
        //    A host that supplies no transport keeps the bpm parameter in charge.
        const Transport& transport = context.transport;
        const bool hostTransport = transport.playing || transport.ppqPosition != 0.0;
        const double bpm = hostTransport ? transport.bpm : static_cast<double>(dsp_.p[perry::pBpm]);
        if (hostTransport && transport.bpm > 0.0) {
            dsp_.setParam(perry::pBpm,
                          static_cast<float>(perry::jlimit(40.0, 240.0, transport.bpm)));
        }
        dsp_.setHostTransport(transport.playing, transport.playing, transport.ppqPosition, bpm);

        // 3. Notes, MIDI performance controls and parameter changes that ride
        //    the event stream, in host order.
        for (const Event& event : events) {
            switch (event.type) {
                case EventType::NoteOn:
                    if (event.note >= 0 && event.note <= 127) {
                        dsp_.handleInputNoteOn(event.note, event.value);
                    }
                    break;
                case EventType::NoteOff:
                    if (event.note >= 0 && event.note <= 127) dsp_.handleInputNoteOff(event.note);
                    break;
                case EventType::Midi:
                    handleMidi(event.midi[0], event.midi[1], event.midi[2]);
                    break;
                case EventType::ParamValue:
                case EventType::Transport:
                    break;
            }
        }

        // MIDI-driven bend/wheel stay in effect across blocks until the host
        // parameter itself moves again (same contract as the original).
        dsp_.setParam(perry::pPitchBend, midiPitchBend_);
        dsp_.setParam(perry::pModWheel, midiModWheel_);

        // 4. Render.
        dsp_.render(audio.channels, audio.numChannels, audio.numFrames);

        // 5. Meter and scope transport.
        float peakL = 0.0f;
        float peakR = 0.0f;
        const bool hasRight = audio.numChannels > 1 && audio.channels[1] != nullptr;
        for (int i = 0; i < audio.numFrames; ++i) {
            const float l = audio.channels[0][i];
            const float r = hasRight ? audio.channels[1][i] : l;
            peakL = std::max(peakL, std::fabs(l));
            peakR = std::max(peakR, std::fabs(r));
            scope_.write(l, r);
        }
        meters_.setValue(meterL_, toDb(peakL));
        meters_.setValue(meterR_, toDb(peakR));
    }

    // --------------------------------------------------------------- parameters
    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index >= 0 && index < kNumParams) {
            targets_[static_cast<std::size_t>(index)].store(plainValue,
                                                           std::memory_order_relaxed);
        }
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // ------------------------------------------------------------------- state
    //
    // Payload (after the OPK chunk header):
    //   u32 magic 'PRSY' | u16 version | u16 reserved | u32 program
    //   u32 paramCount | { u64 stableId, f32 plain } * paramCount
    //   FX config | Arp config | sample paths/names
    // Unknown trailing data is ignored; a wrong magic or a newer version
    // rejects the chunk instead of misreading it.
    static constexpr std::uint32_t kStateMagic = 0x59525350u; // 'PRSY'
    static constexpr std::uint16_t kStateVersion = 1;

    void saveState(StateWriter& writer) const override {
        writer.writeU32(kStateMagic);
        writer.writeU16(kStateVersion);
        writer.writeU16(0);
        writer.writeU32(static_cast<std::uint32_t>(currentProgram_));
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(paramValue(i));
        }
        writeFx(writer, dsp_.getFxConfigCopy());
        writeArp(writer, dsp_.getArpConfigCopy());
        writer.writeString(oneShotPath_);
        writer.writeString(oneShotName_);
        writer.writeString(cracklePath_);
        writer.writeString(crackleName_);
    }

    bool loadState(StateReader& reader) override {
        dsp_.drainRetiredSamples();
        std::uint32_t magic = 0;
        std::uint16_t version = 0;
        std::uint16_t reserved = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;
        if (!reader.readU16(version) || version > kStateVersion) return false;
        if (!reader.readU16(reserved)) return false;

        std::uint32_t program = 0;
        std::uint32_t count = 0;
        if (!reader.readU32(program) || !reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kNumParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float value = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(value)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam) paramChanged(index, value);
        }
        currentProgram_ = static_cast<int>(program);

        perry::FxConfig fx = dsp_.getFxConfigCopy();
        if (!readFx(reader, fx)) return false;
        dsp_.setFxConfig(fx);

        perry::ArpConfig arp = dsp_.getArpConfigCopy();
        if (!readArp(reader, arp)) return false;
        dsp_.setArpConfig(arp);

        std::string_view text;
        if (!reader.readString(text)) return false;
        oneShotPath_.assign(text);
        if (!reader.readString(text)) return false;
        oneShotName_.assign(text);
        if (!reader.readString(text)) return false;
        cracklePath_.assign(text);
        if (!reader.readString(text)) return false;
        crackleName_.assign(text);

        // Best effort: external sample files are reloaded from their saved
        // path. Missing files leave the slot empty rather than failing the load.
        if (!oneShotPath_.empty()) loadSampleFile(oneShotPath_, true);
        if (!cracklePath_.empty()) loadSampleFile(cracklePath_, false);
        return true;
    }

    // -------------------------------------------------------------- programs
    int numPrograms() const override { return static_cast<int>(factoryPresets().size()); }

    const char* programName(int index) const override {
        const auto& presets = factoryPresets();
        if (index < 0 || index >= static_cast<int>(presets.size())) return nullptr;
        return presets[static_cast<std::size_t>(index)].name;
    }

    int currentProgram() const override { return currentProgram_; }

    void setProgram(int index) override {
        const auto& presets = factoryPresets();
        if (index < 0 || index >= static_cast<int>(presets.size())) return;
        dsp_.drainRetiredSamples();
        currentProgram_ = index;
        for (int i = 0; i < kNumParams; ++i) {
            paramChanged(i, params_.info(i).defaultValue);
        }
        for (const auto& entry : presets[static_cast<std::size_t>(index)].params) {
            const ParamIndex found = params_.find(entry.id);
            if (found != kInvalidParam) paramChanged(found, entry.value);
        }
    }

    // ---------------------------------------------------------------- ui hook
    std::string uiStateJson() override { return sampleStateJson(); }

    // File actions: load.oneshot / load.crackle / clear.oneshot / clear.crackle.
    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        dsp_.drainRetiredSamples();
        if (actionId == "load.oneshot") {
            loadSampleFile(std::string(payload), true);
            return sampleStateJson();
        }
        if (actionId == "load.crackle") {
            loadSampleFile(std::string(payload), false);
            return sampleStateJson();
        }
        if (actionId == "clear.oneshot") {
            dsp_.clearOneShotSample();
            oneShotPath_.clear();
            oneShotName_.clear();
            return sampleStateJson();
        }
        if (actionId == "clear.crackle") {
            dsp_.clearCrackleSample();
            cracklePath_.clear();
            crackleName_.clear();
            return sampleStateJson();
        }
        return {};
    }

  private:
    float target(int index) const noexcept {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    static float toDb(float peak) noexcept {
        return 20.0f * std::log10(std::max(peak, 1.0e-6f));
    }

    void resetMeters() noexcept {
        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
    }

    void handleMidi(std::uint8_t status, std::uint8_t data1, std::uint8_t data2) noexcept {
        const std::uint8_t type = status & 0xF0u;
        if (type == 0x90u && data2 > 0) {
            dsp_.handleInputNoteOn(data1, static_cast<float>(data2) / 127.0f);
        } else if (type == 0x80u || (type == 0x90u && data2 == 0)) {
            dsp_.handleInputNoteOff(data1);
        } else if (type == 0xE0u) {
            // Pitch wheel: 14-bit, centred at 8192.
            const int raw = (static_cast<int>(data2) << 7) | static_cast<int>(data1);
            midiPitchBend_ = perry::jlimit(-1.0f, 1.0f, (static_cast<float>(raw) - 8192.0f) / 8192.0f);
        } else if (type == 0xB0u && data1 == 1u) {
            midiModWheel_ = perry::jlimit(0.0f, 1.0f, static_cast<float>(data2) / 127.0f);
        } else if (type == 0xB0u && (data1 == 120u || (data1 >= 123u && data1 <= 127u))) {
            dsp_.arpReleaseAll();
            dsp_.allNotesOffInternal();
        }
    }

    // Applies every stored target to the DSP, except the two MIDI performance
    // controls: a host-automation move wins, otherwise the last MIDI value
    // stays in effect.
    void syncDspParams() noexcept {
        for (int i = 0; i < kNumParams; ++i) {
            if (i == perry::pPitchBend || i == perry::pModWheel) continue;
            dsp_.setParam(i, target(i));
        }
        const float hostPitchBend = target(perry::pPitchBend);
        if (hostPitchBend != lastHostPitchBend_) {
            lastHostPitchBend_ = hostPitchBend;
            midiPitchBend_ = hostPitchBend;
        }
        const float hostModWheel = target(perry::pModWheel);
        if (hostModWheel != lastHostModWheel_) {
            lastHostModWheel_ = hostModWheel;
            midiModWheel_ = hostModWheel;
        }
        dsp_.setParam(perry::pPitchBend, midiPitchBend_);
        dsp_.setParam(perry::pModWheel, midiModWheel_);
    }

    // ------------------------------------------------------ sample file slots
    bool loadSampleFile(const std::string& path, bool oneShot) {
        std::vector<float> mono;
        double rate = 0.0;
        std::string error;
        if (!perry::loadWavMono(path, mono, rate, error)) {
            lastSampleError_ = error;
            return false;
        }
        if (oneShot) dsp_.setOneShotSample(mono, rate == 0.0 ? sampleRate_ : rate);
        else dsp_.setCrackleSample(mono, rate == 0.0 ? sampleRate_ : rate);

        const std::size_t slash = path.find_last_of("\\/");
        const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
        const std::size_t dot = file.find_last_of('.');
        const std::string name = dot == std::string::npos ? file : file.substr(0, dot);
        if (oneShot) {
            oneShotPath_ = path;
            oneShotName_ = name;
        } else {
            cracklePath_ = path;
            crackleName_ = name;
        }
        lastSampleError_.clear();
        return true;
    }

    std::string sampleStateJson() const {
        std::string json = "{\"oneShot\":\"";
        json += escapeJson(oneShotName_);
        json += "\",\"crackle\":\"";
        json += escapeJson(crackleName_);
        json += "\",\"error\":\"";
        json += escapeJson(lastSampleError_);
        json += "\"}";
        return json;
    }

    static std::string escapeJson(const std::string& text) {
        std::string out;
        out.reserve(text.size());
        for (const char c : text) {
            if (c == '"' || c == '\\') out.push_back('\\');
            if (static_cast<unsigned char>(c) < 0x20u) continue;
            out.push_back(c);
        }
        return out;
    }

    // ------------------------------------------------------- state helpers
    static void writeFx(StateWriter& w, const perry::FxConfig& fx) {
        w.writeU8(fx.enabled ? 1 : 0);
        w.writeF32(fx.macro);
        w.writeU8(fx.seqEnabled ? 1 : 0);
        w.writeU32(static_cast<std::uint32_t>(fx.seqRateIndex));
        w.writeF32(fx.seqAmount);
        for (const auto& step : fx.steps) {
            w.writeF32(step.value);
            w.writeU8(step.enabled ? 1 : 0);
        }
        w.writeU8(fx.distOn ? 1 : 0);
        w.writeF32(fx.distDrive);
        w.writeF32(fx.distTone);
        w.writeF32(fx.distMix);
        w.writeU8(fx.filterOn ? 1 : 0);
        w.writeU32(static_cast<std::uint32_t>(fx.filterMode));
        w.writeF32(fx.filterCutoff);
        w.writeF32(fx.filterRes);
        w.writeF32(fx.filterMix);
        w.writeU8(fx.chorusOn ? 1 : 0);
        w.writeF32(fx.chorusRate);
        w.writeF32(fx.chorusDepth);
        w.writeF32(fx.chorusMix);
        w.writeU8(fx.delayOn ? 1 : 0);
        w.writeU8(fx.delaySync ? 1 : 0);
        w.writeF32(fx.delayMs);
        w.writeU32(static_cast<std::uint32_t>(fx.delayDiv));
        w.writeF32(fx.delayFeedback);
        w.writeF32(fx.delayMix);
        w.writeU8(fx.reverbOn ? 1 : 0);
        w.writeF32(fx.reverbSize);
        w.writeF32(fx.reverbDamp);
        w.writeF32(fx.reverbMix);
    }

    static bool readFx(StateReader& r, perry::FxConfig& fx) {
        std::uint8_t b = 0;
        std::uint32_t u = 0;
        if (!r.readU8(b)) return false;
        fx.enabled = b != 0;
        if (!r.readF32(fx.macro)) return false;
        if (!r.readU8(b)) return false;
        fx.seqEnabled = b != 0;
        if (!r.readU32(u)) return false;
        fx.seqRateIndex = static_cast<int>(u);
        if (!r.readF32(fx.seqAmount)) return false;
        for (auto& step : fx.steps) {
            if (!r.readF32(step.value) || !r.readU8(b)) return false;
            step.enabled = b != 0;
        }
        if (!r.readU8(b)) return false;
        fx.distOn = b != 0;
        if (!r.readF32(fx.distDrive) || !r.readF32(fx.distTone) || !r.readF32(fx.distMix)) return false;
        if (!r.readU8(b)) return false;
        fx.filterOn = b != 0;
        if (!r.readU32(u)) return false;
        fx.filterMode = static_cast<int>(u);
        if (!r.readF32(fx.filterCutoff) || !r.readF32(fx.filterRes) || !r.readF32(fx.filterMix)) return false;
        if (!r.readU8(b)) return false;
        fx.chorusOn = b != 0;
        if (!r.readF32(fx.chorusRate) || !r.readF32(fx.chorusDepth) || !r.readF32(fx.chorusMix)) return false;
        if (!r.readU8(b)) return false;
        fx.delayOn = b != 0;
        if (!r.readU8(b)) return false;
        fx.delaySync = b != 0;
        if (!r.readF32(fx.delayMs) || !r.readU32(u)) return false;
        fx.delayDiv = static_cast<int>(u);
        if (!r.readF32(fx.delayFeedback) || !r.readF32(fx.delayMix)) return false;
        if (!r.readU8(b)) return false;
        fx.reverbOn = b != 0;
        return r.readF32(fx.reverbSize) && r.readF32(fx.reverbDamp) && r.readF32(fx.reverbMix);
    }

    static void writeArp(StateWriter& w, const perry::ArpConfig& arp) {
        w.writeU8(arp.enabled ? 1 : 0);
        w.writeU32(static_cast<std::uint32_t>(arp.pattern));
        w.writeU32(static_cast<std::uint32_t>(arp.rateIndex));
        w.writeU32(static_cast<std::uint32_t>(arp.octaves));
        w.writeU8(arp.latch ? 1 : 0);
        w.writeF32(arp.swing);
        w.writeF32(arp.gate);
        w.writeU8(arp.chordEnabled ? 1 : 0);
        w.writeU32(static_cast<std::uint32_t>(arp.chordVoicing));
        w.writeU32(static_cast<std::uint32_t>(arp.chordInversion));
        for (const auto& step : arp.steps) {
            w.writeU8(step.active ? 1 : 0);
            w.writeF32(step.velocity);
            w.writeU32(static_cast<std::uint32_t>(step.pitchOffset));
            w.writeU32(static_cast<std::uint32_t>(step.ratchet));
            w.writeF32(step.probability);
        }
    }

    static bool readArp(StateReader& r, perry::ArpConfig& arp) {
        std::uint8_t b = 0;
        std::uint32_t u = 0;
        if (!r.readU8(b)) return false;
        arp.enabled = b != 0;
        if (!r.readU32(u)) return false;
        arp.pattern = static_cast<int>(u);
        if (!r.readU32(u)) return false;
        arp.rateIndex = static_cast<int>(u);
        if (!r.readU32(u)) return false;
        arp.octaves = static_cast<int>(u);
        if (!r.readU8(b)) return false;
        arp.latch = b != 0;
        if (!r.readF32(arp.swing) || !r.readF32(arp.gate)) return false;
        if (!r.readU8(b)) return false;
        arp.chordEnabled = b != 0;
        if (!r.readU32(u)) return false;
        arp.chordVoicing = static_cast<int>(u);
        if (!r.readU32(u)) return false;
        arp.chordInversion = static_cast<std::int32_t>(u);
        for (auto& step : arp.steps) {
            if (!r.readU8(b)) return false;
            step.active = b != 0;
            if (!r.readF32(step.velocity) || !r.readU32(u)) return false;
            step.pitchOffset = static_cast<std::int32_t>(u);
            if (!r.readU32(u)) return false;
            step.ratchet = static_cast<int>(u);
            if (!r.readF32(step.probability)) return false;
        }
        return true;
    }

    // ------------------------------------------------------ factory presets
    struct PresetEntry {
        const char* id;
        float value;
    };
    struct Preset {
        const char* name;
        std::span<const PresetEntry> params;
    };

    static const std::vector<Preset>& factoryPresets() {
        static const PresetEntry warm[] = {
            {"cutoff", 2200.0f}, {"resonance", 18.0f}, {"drive", 12.0f}, {"filter_env_amt", 28.0f},
            {"amp_a", 0.45f}, {"amp_d", 0.8f}, {"amp_s", 0.82f}, {"amp_r", 1.6f},
            {"filt_a", 0.35f}, {"filt_d", 0.9f}, {"filt_s", 0.35f}, {"filt_r", 1.2f},
            {"osc1_level", 80.0f}, {"osc2_level", 65.0f}, {"osc2_detune", -6.0f},
            {"lfo_enabled", 1.0f}, {"lfo_rate", 0.35f}, {"lfo_depth", 18.0f},
            {"vinyl_bypass", 0.0f}, {"crackle_gain", 12.0f}, {"wow_depth", 18.0f},
            {"master_volume", 78.0f}};
        static const PresetEntry pluck[] = {
            {"cutoff", 520.0f}, {"resonance", 32.0f}, {"drive", 28.0f}, {"filter_env_amt", 72.0f},
            {"amp_a", 0.002f}, {"amp_d", 0.22f}, {"amp_s", 0.18f}, {"amp_r", 0.12f},
            {"filt_a", 0.002f}, {"filt_d", 0.18f}, {"filt_s", 0.08f}, {"filt_r", 0.10f},
            {"osc1_level", 90.0f}, {"osc2_level", 55.0f}, {"osc2_oct", -1.0f}, {"sub_level", 35.0f},
            {"master_volume", 82.0f}, {"vinyl_bypass", 1.0f}};
        static const PresetEntry lead[] = {
            {"cutoff", 6200.0f}, {"resonance", 20.0f}, {"drive", 16.0f}, {"filter_env_amt", 40.0f},
            {"amp_a", 0.01f}, {"amp_d", 0.28f}, {"amp_s", 0.78f}, {"amp_r", 0.22f},
            {"filt_a", 0.01f}, {"filt_d", 0.25f}, {"filt_s", 0.45f}, {"filt_r", 0.2f},
            {"osc1_level", 85.0f}, {"osc2_level", 75.0f}, {"osc2_detune", 7.0f}, {"glide", 0.06f},
            {"master_volume", 76.0f}};
        static const PresetEntry lofi[] = {
            {"cutoff", 1800.0f}, {"resonance", 10.0f}, {"drive", 10.0f}, {"filter_env_amt", 22.0f},
            {"amp_a", 0.02f}, {"amp_d", 0.45f}, {"amp_s", 0.55f}, {"amp_r", 0.35f},
            {"filt_a", 0.01f}, {"filt_d", 0.35f}, {"filt_s", 0.3f}, {"filt_r", 0.3f},
            {"osc1_level", 78.0f}, {"osc2_level", 60.0f}, {"vinyl_bypass", 0.0f},
            {"crackle_gain", 22.0f}, {"wow_depth", 26.0f}, {"flutter_depth", 12.0f}, {"sat_drive", 20.0f},
            {"master_volume", 76.0f}};
        static const std::vector<Preset> presets = {
            {"Init (Default)", {}},
            {"Warm Vinyl Pad", warm},
            {"Pluck Bass", pluck},
            {"Bright Lead", lead},
            {"Lo-Fi Keys", lofi},
        };
        return presets;
    }

    // ---------------------------------------------------------------- members
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    Scope scope_;
    perry::PerryDSP dsp_;
    std::array<std::atomic<float>, kNumParams> targets_{};
    double sampleRate_ = kDefaultSampleRate;

    // Audio-thread bookkeeping for MIDI performance controls.
    float lastHostPitchBend_ = 0.0f;
    float lastHostModWheel_ = 0.0f;
    float midiPitchBend_ = 0.0f;
    float midiModWheel_ = 0.0f;

    // Message-thread sample slot bookkeeping.
    std::string oneShotPath_;
    std::string oneShotName_;
    std::string cracklePath_;
    std::string crackleName_;
    std::string lastSampleError_;

    int currentProgram_ = 0;
};

} // namespace opk::plugins
