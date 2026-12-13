#pragma once

// Stringer on OPK: a physically modelled guitar/bass instrument.
//
// Ported from the JUCE plugin at E:\VST PLUGINS\stringer (src/PluginProcessor,
// src/dsp). The DSP headers in src/stringer (Engine.h, StringerTools.h,
// AnalogCore.hpp) are the original engine sources; Engine.h's only JUCE
// dependency was the utility surface (jlimit/jmax/jmin/MathConstants/uint32),
// supplied framework-free by StringerCompat.h. The processor code is rewritten
// against opk::Plugin: parameters arrive through a ParamRegistry, MIDI through
// opk::Event, and the output block replaces juce::AudioBuffer.
//
// Parameter ids are the lowercase OPK ids from params.json, in the original
// Params.h order. The Param enum indexes that order: never reorder it.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

#include <opk/plugin.h>
#include <opk/response.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "opk_params.generated.h"
#include "stringer/Engine.h"
#include "stringer/Presets.h"

namespace opk::plugins {

using forme::kDelaySize;
using forme::kMaxStrings;
using forme::kMaxVoices;

// ---------------------------------------------------------------------------
// Engine settings, derived once per block from the parameter tree.
// (stringer/src/PluginProcessor.cpp, FormeAudioProcessor::EngineSettings.)
// ---------------------------------------------------------------------------
struct StringerEngineSettings
{
    int   instrument = 1;
    int   quality = 1;
    float outputGain = 1.0f;
    float width = 1.0f;

    float t60 = 3.0f;
    float brightness = 0.5f;
    float inharmonicity = 0.3f;
    float detuneCents = 4.0f;
    float pluckPos = 0.14f;
    float pluckForce = 0.6f;
    float pickTransient = 0.45f;
    float excitationShape = 0.70f;
    float bodyRes = 0.5f, bodyQ = 0.4f, air = 0.5f;

    int   selector = 4;
    float pickupHeight = 0.5f, inductance = 0.5f, cable = 0.4f;
    float bodyCoupling = 0.5f;
    float fretNoise = 0.22f;
    float glideSecs = 0.15f;
    float volume = 0.85f, tone = 0.7f, toneCapUF = 0.047f;

    int   micPos = 1;
    float micDistance = 0.35f;

    int   articulation = 0;
    float bendRange = 2.0f;
    float velocityCurve = 0.5f;
    int   dispersionStages = 2;
    int   bodyModes = 8;
    float humanize = 0.1f;

    int   tuningPreset = 0;
    float stringGauge = 1.0f;
    bool  twelveString = false;
    float sympathy = 0.0f;

    bool electric = true;
};

// ---------------------------------------------------------------------------
class StringerPlugin final : public Plugin
{
  public:
    enum Param : int
    {
        kInstrument = 0, kQuality, kOutputLevel, kStereoWidth,
        kStringGauge, kStringMode, kTuning, kCapo,
        kDecay, kBrightness, kInharmonicity, kDetune,
        kBodyResonance, kBodyQ, kBodyCoupling, kSympathy, kAirCavity,
        kPluckPosition, kPluckForce, kPickMaterial, kFretNoise, kHumanize,
        kSelector, kPickupHeight, kPickupInductance, kCableCapacitance,
        kVolume, kTone, kToneCap,
        kMicPosition, kMicDistance,
        kArticulation, kBendRange, kGlide, kVelocityCurve,
        kNumParams,
    };

    StringerPlugin() noexcept
    {
        static_assert(opk::generated::kStringerParams.size() == kNumParams,
                      "params.json and the Param enum are out of sync");
        opk::generated::registerStringerParams(params_);
        opk::generated::registerStringerMeters(meters_);
        meterL_ = meters_.find("out.l");
        meterR_ = meters_.find("out.r");
        meterVoices_ = meters_.find("voices");
        meterClip_ = meters_.find("clip");
        meterCpu_ = meters_.find("cpu");
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
    }

    const PluginInfo& info() const noexcept override
    {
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
    ResponseCurve* response() noexcept override { return &response_; }

    // No host latency: the capture-distance delay is part of the acoustic
    // instrument's sound, not a processing delay to compensate.
    int latencySamples() const override { return 0; }

    // ---- Factory presets as host programs (stringer/src/Presets.h) ----------
    int numPrograms() const override { return stringer::presets::factoryPresetCount(); }

    const char* programName(int index) const override
    {
        if (index < 0 || index >= stringer::presets::factoryPresetCount()) return nullptr;
        return stringer::presets::factoryPreset(index).name;
    }

    int currentProgram() const override { return currentProgram_.load(std::memory_order_relaxed); }

    // A preset is a complete patch: every parameter returns to its default
    // first, then the preset's own values are applied. Deterministic recall.
    void setProgram(int index) override
    {
        const int n = stringer::presets::factoryPresetCount();
        if (index < 0 || index >= n) return;

        presetLoading_.store(true, std::memory_order_relaxed);
        for (int i = 0; i < kNumParams; ++i) {
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        }
        const auto& preset = stringer::presets::factoryPreset(index);
        for (int e = 0; e < preset.count; ++e) {
            const ParamIndex param = params_.find(preset.entries[e].id);
            if (param != kInvalidParam) {
                targets_[static_cast<std::size_t>(param)].store(
                    params_.info(param).clamp(preset.entries[e].value),
                    std::memory_order_relaxed);
            }
        }
        presetLoading_.store(false, std::memory_order_relaxed);

        currentProgram_.store(index, std::memory_order_relaxed);
        presetModified_.store(false, std::memory_order_relaxed);
    }

    // ---- UI state ----------------------------------------------------------
    // Preset selection / modified flag and the sounding-note map (the original
    // WebView telemetry's `notes`, `preset` and `presetModified`).
    std::string uiStateJson() override
    {
        std::string out;
        out.reserve(512);
        out += "{\"preset\":";
        appendInt(out, currentProgram_.load(std::memory_order_relaxed));
        out += ",\"presetName\":\"";
        out += stringer::presets::factoryPreset(currentProgram_.load(std::memory_order_relaxed)).name;
        out += "\",\"modified\":";
        out += presetModified_.load(std::memory_order_relaxed) ? "true" : "false";
        out += ",\"notes\":[";
        bool first = true;
        for (int i = 0; i < kMaxVoices; ++i) {
            const int stringIdx = noteString_[static_cast<std::size_t>(i)].load(
                std::memory_order_relaxed);
            if (stringIdx < 0) continue;
            if (!first) out += ',';
            first = false;
            out += "{\"string\":";
            appendInt(out, stringIdx);
            out += ",\"fret\":";
            appendInt(out, noteFret_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
            out += '}';
        }
        out += "]}";
        return out;
    }

    // ---- Lifecycle ---------------------------------------------------------
    void prepare(const PrepareContext& context) override
    {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        sampleRateHz_ = sampleRate_;

        // One shared dispersion table for all voices: the design depends only
        // on the note, not on which voice plays it.
        dispersion_.prepare(sampleRate_);

        for (auto& v : voices_) {
            v.str.prepare(sampleRate_);
            v.partner.prepare(sampleRate_);
            v.str.attachDispersionBank(&dispersion_);
            v.partner.attachDispersionBank(&dispersion_);
        }

        // Sympathetic bank: six real open strings, silent until the matrix
        // drives them. They share the same dispersion table.
        for (auto& s : sympathy_) {
            s.prepare(sampleRate_);
            s.attachDispersionBank(&dispersion_);
        }
        sympathyMatrix_.prepare(sampleRate_);

        body_.prepare(sampleRate_);
        for (auto& p : pickups_) p.prepare(sampleRate_);
        ampElectric_.prepare(sampleRate_, 0x51ED2701u);
        ampAcoustic_.prepare(sampleRate_, 0x1B39A7D5u);
        rumbleL_.setHighPass(48.0f, sampleRate_);
        rumbleR_.setHighPass(48.0f, sampleRate_);
        circuit_.reset();
        micDelay_.prepare(kDelaySize);
        micDelay_.clear();
        micTone_.reset();
        acousticDistance_.reset();

        fretboard_.nStrings = 6;

        // Body-response grid for the UI graph: 20 Hz .. 20 kHz, log spaced.
        {
            std::array<float, opk::ResponseCurve::kCapacity> grid{};
            for (int i = 0; i < opk::ResponseCurve::kCapacity; ++i) {
                const float t = static_cast<float>(i) /
                                static_cast<float>(opk::ResponseCurve::kCapacity - 1);
                grid[static_cast<std::size_t>(i)] = 20.0f * std::pow(1000.0f, t);
            }
            response_.setFrequencyGrid(grid.data(), opk::ResponseCurve::kCapacity);
            responseHash_ = -1.0f;
        }

        reset();
    }

    void reset() override
    {
        for (auto& v : voices_) {
            v.str.reset();
            v.partner.reset();
            v.midi = -1; v.stringIdx = -1; v.fret = -1; v.channel = 0;
            v.held = false; v.paired = false; v.partnerGain = 1.0f;
            v.partnerDetuneCents = 0.0f; v.startOrder = 0; v.vel = 0.8f;
        }
        for (auto& s : sympathy_) s.reset();
        sympathyMatrix_.reset();
        courseBusy_.fill(false);
        sympathyActive_ = false;
        sympathyDirty_ = true;
        sympathyHash_ = -1.0f;
        lastSymOpen_.fill(0.0);

        body_.reset();
        for (auto& p : pickups_) p.reset();
        ampElectric_.reset();
        ampAcoustic_.reset();
        rumbleL_.reset();
        rumbleR_.reset();
        circuit_.reset();
        micDelay_.clear();
        micTone_.reset();
        acousticDistance_.reset();

        lastFret_.fill(-1);
        pitchBendSemis_ = 0.0f;
        noteCounter_ = 0;
        voiceSeed_ = 0x1234567u;

        peakL_ = 0.0f;
        peakR_ = 0.0f;
        clipCount_.store(0, std::memory_order_relaxed);
        cpuLoad_ = 0.0f;

        for (auto& n : noteString_) n.store(-1, std::memory_order_relaxed);
        for (auto& n : noteFret_) n.store(-1, std::memory_order_relaxed);

        for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
        scope_.clear();
    }

    // ---- Audio -------------------------------------------------------------
    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override
    {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;
        const int n = audio.numFrames;
        if (n <= 0) return;

        float* const left = audio.channels[0];
        if (left == nullptr) return;
        float* const right = audio.numChannels > 1 ? audio.channels[1] : nullptr;

        // The instrument adds into a cleared output (the original
        // processBlock() calls buffer.clear()).
        std::fill_n(left, static_cast<std::size_t>(n), 0.0f);
        if (right != nullptr) std::fill_n(right, static_cast<std::size_t>(n), 0.0f);

        const auto tStart = std::chrono::steady_clock::now();

        // 1. Parameter automation. The engine reads its controls once per
        //    block, exactly like the APVTS-backed original, so every parameter
        //    event is applied before the block snapshot is taken.
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value), std::memory_order_relaxed);
            }
        }

        const StringerEngineSettings s = readSettings();
        refreshFretboard(s);

        // Body and pickup configuration is block-rate; only the string is
        // per-sample.
        body_.setProfile(s.instrument, s.bodyRes, s.bodyQ, s.air, s.bodyModes);
        updateResponse(s);
        configureSympathy(s);

        // 2. Sample-accurate rendering around note/MIDI events.
        int pos = 0;
        for (const Event& event : events) {
            if (event.type == EventType::ParamValue) continue;
            const int at = std::clamp(static_cast<int>(event.sampleOffset), pos, n);
            if (at > pos) {
                renderChunk(left, right, pos, at - pos, s);
                pos = at;
            }
            handleEvent(event, s);
        }
        if (pos < n) renderChunk(left, right, pos, n - pos, s);

        // 3. Telemetry.
        const float elapsed = std::chrono::duration<float>(
            std::chrono::steady_clock::now() - tStart).count();
        const float blockSecs = static_cast<float>(n) / static_cast<float>(sampleRateHz_);
        if (blockSecs > 0.0f) {
            const float load = 100.0f * elapsed / blockSecs;
            cpuLoad_ = cpuLoad_ * 0.85f + load * 0.15f;
        }
        meters_.setValue(meterCpu_, std::min(cpuLoad_, 100.0f));

        float pl = 0.0f, pr = 0.0f;
        for (int i = 0; i < n; ++i) {
            pl = std::max(pl, std::fabs(left[i]));
            if (right != nullptr) pr = std::max(pr, std::fabs(right[i]));
        }
        if (right == nullptr) pr = pl;

        peakL_ = std::max(pl, peakL_ * 0.82f);
        peakR_ = std::max(pr, peakR_ * 0.82f);
        meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL_, 1e-6f)));
        meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR_, 1e-6f)));

        // Clipping is the output transformer hitting the supply rails, so the
        // stage reports it directly instead of relying on a >1.0 buffer read.
        const bool saturating = ampElectric_.takeClip() | ampAcoustic_.takeClip();
        if (saturating || pl > 1.0f || pr > 1.0f) {
            clipCount_.fetch_add(1, std::memory_order_relaxed);
        }
        meters_.setValue(meterClip_, static_cast<float>(clipCount_.load(std::memory_order_relaxed)));

        int active = 0;
        for (int i = 0; i < kMaxVoices; ++i) {
            if (voices_[static_cast<std::size_t>(i)].isActive()) {
                noteString_[static_cast<std::size_t>(i)].store(
                    voices_[static_cast<std::size_t>(i)].stringIdx, std::memory_order_relaxed);
                noteFret_[static_cast<std::size_t>(i)].store(
                    voices_[static_cast<std::size_t>(i)].fret, std::memory_order_relaxed);
                ++active;
            } else {
                noteString_[static_cast<std::size_t>(i)].store(-1, std::memory_order_relaxed);
                noteFret_[static_cast<std::size_t>(i)].store(-1, std::memory_order_relaxed);
            }
        }
        meters_.setValue(meterVoices_, static_cast<float>(active));

        // A course that was held and is now free gets its open sympathetic
        // string back (silently).
        std::array<bool, kMaxStrings> busy {};
        for (auto& v : voices_)
            if (v.held && v.stringIdx >= 0 && v.stringIdx < kMaxStrings)
                busy[static_cast<std::size_t>(v.stringIdx)] = true;

        if (sympathyActive_) {
            for (int c = 0; c < numStrings_ && c < kMaxStrings; ++c)
                if (courseBusy_[static_cast<std::size_t>(c)] &&
                    !busy[static_cast<std::size_t>(c)]) {
                    startSympatheticString(c, s);
                }
        }
        courseBusy_ = busy;

        // Waveform feed for the UI scope.
        for (int i = 0; i < n; ++i) {
            scope_.write(left[i], right != nullptr ? right[i] : left[i]);
        }
        (void) context;
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override
    {
        if (index >= 0 && index < kNumParams) {
            targets_[static_cast<std::size_t>(index)].store(plainValue,
                                                           std::memory_order_relaxed);
            // A user/host edit after a preset load marks the patch modified,
            // exactly like the APVTS listener in the original. Program recall
            // gates it so its own writes do not set the flag.
            if (!presetLoading_.load(std::memory_order_relaxed)) {
                presetModified_.store(true, std::memory_order_relaxed);
            }
        }
    }

    float paramValue(ParamIndex index) const noexcept override
    {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    // State payload v1:
    //   u32 magic "STRG" | u32 paramCount | paramCount x (u64 stableId, f32 normalised)
    //   u32 programIndex | u8 presetModified
    // The adapter chunk header carries the version and CRC-32. A payload that
    // ends after the parameter entries (older save) keeps program 0 / clean.
    void saveState(StateWriter& writer) const override
    {
        writer.writeU32(kStateMagic);
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
        writer.writeU32(static_cast<std::uint32_t>(
            std::max(0, currentProgram_.load(std::memory_order_relaxed))));
        writer.writeU8(presetModified_.load(std::memory_order_relaxed) ? 1u : 0u);
    }

    bool loadState(StateReader& reader) override
    {
        std::uint32_t magic = 0;
        if (!reader.readU32(magic) || magic != kStateMagic) return false;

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

        std::uint32_t program = 0;
        if (reader.readU32(program)) {
            currentProgram_.store(
                std::clamp(static_cast<int>(program), 0,
                           std::max(0, stringer::presets::factoryPresetCount() - 1)),
                std::memory_order_relaxed);
            std::uint8_t modified = 0;
            if (reader.readU8(modified)) {
                presetModified_.store(modified != 0, std::memory_order_relaxed);
            }
        }
        return true;
    }

  private:
    // -----------------------------------------------------------------------
    // Voice: one played string, plus the second string of a 12-string course.
    // -----------------------------------------------------------------------
    struct Voice
    {
        forme::StringVoice str;
        forme::StringVoice partner;   // second string of a 12-string course
        int midi = -1, stringIdx = -1, fret = -1, channel = 0;
        bool held = false;
        bool paired = false;
        float partnerGain = 1.0f;      // level of the second course string
        float partnerDetuneCents = 0.0f;
        int startOrder = 0;
        float vel = 0.8f;

        bool isActive() const noexcept { return str.isActive() || partner.isActive(); }
    };

    // Level of the sympathetic bank in the bridge sum. The bank is already
    // driven at ~-30 dB through the matrix; this trims its contribution to the
    // body so a six-string chord does not turn into a twelve-string one.
    static constexpr float kSympathyOut = 0.90f;
    static constexpr std::uint32_t kStateMagic = 0x47525453u; // "STRG"

    // JUCE's juce::IIRFilter (2nd-order high-pass at 48 Hz) rewritten as an
    // RBJ biquad: same bilinear-transform response, no framework dependency.
    struct HighPassBiquad
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f;

        void setHighPass(float frequencyHz, double sampleRate) noexcept
        {
            const double sr = sampleRate > 8000.0 ? sampleRate : 8000.0;
            const double f = std::clamp(static_cast<double>(frequencyHz), 5.0, 0.45 * sr);
            const double w0 = 2.0 * 3.14159265358979323846 * f / sr;
            const double cosw = std::cos(w0);
            const double sinw = std::sin(w0);
            const double q = 0.7071067811865476;
            const double alpha = sinw / (2.0 * q);
            const double a0 = 1.0 + alpha;
            b0 = static_cast<float>((1.0 + cosw) * 0.5 / a0);
            b1 = static_cast<float>(-(1.0 + cosw) / a0);
            b2 = b0;
            a1 = static_cast<float>(-2.0 * cosw / a0);
            a2 = static_cast<float>((1.0 - alpha) / a0);
            reset();
        }

        void reset() noexcept { z1 = z2 = 0.0f; }

        inline float process(float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    float raw(int index) const noexcept
    {
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }

    static void appendInt(std::string& out, int value)
    {
        char buffer[16];
        const int n = std::snprintf(buffer, sizeof(buffer), "%d", value);
        if (n > 0) out.append(buffer, static_cast<std::size_t>(n));
    }

    // Port of FormeAudioProcessor::readSettings().
    StringerEngineSettings readSettings() const noexcept
    {
        StringerEngineSettings s;

        s.instrument = std::clamp(static_cast<int>(raw(kInstrument)), 0, 2);
        s.quality = std::clamp(static_cast<int>(raw(kQuality)), 0, 2);
        s.outputGain = std::pow(10.0f, raw(kOutputLevel) / 20.0f);
        s.width = raw(kStereoWidth);

        const float decay = raw(kDecay);
        // Sustain -> fundamental T60. 20 (was 11) after matching the
        // reference's measured decay.
        s.t60 = 0.35f + 20.0f * decay * decay;
        s.brightness = raw(kBrightness);
        s.inharmonicity = raw(kInharmonicity);
        s.detuneCents = raw(kDetune) * 14.0f;
        s.pluckPos = raw(kPluckPosition);
        s.pluckForce = raw(kPluckForce);
        s.bodyRes = raw(kBodyResonance);
        s.bodyQ = raw(kBodyQ);
        s.air = raw(kAirCavity);

        s.selector = std::clamp(static_cast<int>(raw(kSelector)), 0, 4);
        s.pickupHeight = raw(kPickupHeight);
        s.inductance = raw(kPickupInductance);
        s.cable = raw(kCableCapacitance);
        s.bodyCoupling = raw(kBodyCoupling);
        s.sympathy = std::clamp(raw(kSympathy), 0.0f, 1.0f);
        s.fretNoise = raw(kFretNoise);
        s.glideSecs = raw(kGlide);
        s.volume = raw(kVolume);
        s.tone = raw(kTone);

        switch (static_cast<int>(raw(kToneCap))) {
        case 0: s.toneCapUF = 0.022f; break;
        case 1: s.toneCapUF = 0.033f; break;
        default: s.toneCapUF = 0.047f; break;
        }

        s.micPos = std::clamp(static_cast<int>(raw(kMicPosition)), 0, 3);
        s.micDistance = raw(kMicDistance);
        s.articulation = std::clamp(static_cast<int>(raw(kArticulation)), 0, 3);
        s.bendRange = raw(kBendRange);
        s.velocityCurve = raw(kVelocityCurve);
        s.humanize = raw(kHumanize);

        // String set changes mass and stiffness.
        const float gauge = std::clamp(raw(kStringGauge), 0.0f, 2.0f);
        s.stringGauge = gauge;
        s.inharmonicity *= 0.82f + 0.24f * gauge;
        s.t60 *= 0.9f + 0.1f * gauge;

        s.tuningPreset = std::clamp(static_cast<int>(raw(kTuning)), 0, 3);
        s.twelveString = raw(kStringMode) >= 0.5f;

        // Contact material shapes the excitation. The release transient is
        // what makes a pick sound like a pick, so it scales with contact too.
        switch (static_cast<int>(raw(kPickMaterial))) {
        case 0: s.pluckForce *= 0.92f; s.brightness *= 0.94f; s.pickTransient = 0.40f; s.excitationShape = 0.70f; break; // finger
        case 1: s.pluckForce *= 1.00f; s.brightness *= 1.00f; s.pickTransient = 0.55f; s.excitationShape = 0.78f; break; // nail
        case 2: s.pluckForce *= 1.12f; s.brightness *= 1.10f; s.pickTransient = 0.80f; s.excitationShape = 0.85f; break; // pick
        default: s.pluckForce *= 0.80f; s.brightness *= 0.86f; s.pickTransient = 0.22f; s.excitationShape = 0.55f; break; // thumb
        }

        // Quality mode selects real engine resolution, not a gain trim.
        switch (s.quality) {
        case 0: s.dispersionStages = 1; s.bodyModes = 4; break;
        case 1: s.dispersionStages = 2; s.bodyModes = 8; break;
        default: s.dispersionStages = 3; s.bodyModes = 12; break;
        }

        s.electric = (s.instrument != 0);
        return s;
    }

    // Port of refreshFretboard().
    void refreshFretboard(const StringerEngineSettings& s) noexcept
    {
        const int tuning = std::clamp(static_cast<int>(raw(kTuning)), 0, 3);
        const int capo = std::clamp(static_cast<int>(raw(kCapo)), 0, 7);

        openHz_ = forme::TuningTable::openPitches(s.instrument, tuning, capo);
        numStrings_ = (s.instrument == 2) ? 4 : 6;

        fretboard_.nStrings = numStrings_;
        fretboard_.openHz = openHz_;

        // The sympathetic bank follows the instrument and tuning.
        for (int i = 0; i < kMaxStrings; ++i) {
            if (std::abs(openHz_[static_cast<std::size_t>(i)] -
                         lastSymOpen_[static_cast<std::size_t>(i)]) > 1.0e-6) {
                sympathyDirty_ = true;
                break;
            }
        }
        lastSymOpen_ = openHz_;
    }

    // Body admittance magnitude on the response grid, normalised to the peak.
    // Recomputed only when the body profile actually changes.
    void updateResponse(const StringerEngineSettings& s) noexcept
    {
        const float hash = static_cast<float>(s.instrument) + s.bodyRes * 3.1f
                         + s.bodyQ * 5.7f + s.air * 7.3f
                         + static_cast<float>(s.bodyModes) * 11.9f;
        if (hash == responseHash_) return;
        responseHash_ = hash;

        const int count = response_.pointCount();
        if (count <= 0) return;

        std::array<float, opk::ResponseCurve::kCapacity> adm{};
        float peak = 1.0e-9f;
        for (int i = 0; i < count; ++i) {
            const float a = body_.bridgeAdmittance(response_.frequency(i));
            adm[static_cast<std::size_t>(i)] = a;
            peak = std::max(peak, a);
        }
        for (int i = 0; i < count; ++i) {
            response_.setGainDb(i, 20.0f * std::log10(
                std::max(adm[static_cast<std::size_t>(i)], 1.0e-9f) / peak));
        }
    }

    // Port of startSympatheticString().
    void startSympatheticString(int course, const StringerEngineSettings& s) noexcept
    {
        if (course < 0 || course >= numStrings_ || course >= kMaxStrings) return;

        forme::StringSetup setup;
        setup.freq = static_cast<float>(openHz_[static_cast<std::size_t>(course)]);
        setup.brightness = std::clamp(s.brightness * 0.96f, 0.02f, 0.95f);
        setup.t60 = std::max(0.5f, s.t60 * 0.90f);
        setup.inharmonicity = std::clamp(s.inharmonicity, 0.0f, 1.0f);
        setup.detuneCents = s.detuneCents;
        setup.targetB = forme::stringInharmonicity(s.instrument, course, setup.freq,
                                                  setup.inharmonicity);
        setup.dispersionStages = s.dispersionStages;
        setup.fretNoise = 0.0f;
        setup.pickTransient = 0.0f;
        setup.force = 0.0f;
        setup.glideSecs = 0.0f;
        setup.pluckPos = 0.14f;
        setup.outputTrim = 1.0f;
        setup.bodyAbsorption = body_.conductanceLoss(
            setup.freq, std::clamp(s.bodyCoupling, 0.0f, 1.0f));
        setup.silentStart = true;

        sympathy_[static_cast<std::size_t>(course)].start(
            setup, voiceSeed_ ^ (static_cast<std::uint32_t>(course + 1) * 0x9E3779B9u));
    }

    // Port of restartFreeSympatheticStrings().
    void restartFreeSympatheticStrings(const StringerEngineSettings& s) noexcept
    {
        if (!sympathyActive_) return;
        for (int c = 0; c < numStrings_; ++c)
            if (!courseBusy_[static_cast<std::size_t>(c)]) startSympatheticString(c, s);
    }

    // Port of configureSympathy().
    void configureSympathy(const StringerEngineSettings& s) noexcept
    {
        sympathyActive_ = (!s.electric) && numStrings_ >= 6 && s.sympathy > 1.0e-4f;

        if (!sympathyActive_) {
            sympathyMatrix_.setGains(body_, openHz_, numStrings_, 0.0f);
            return;
        }

        // The bank's loop gains depend on the patch, so a change there needs a
        // restart. The hash covers exactly the values startSympatheticString
        // reads.
        const float h = s.t60 * 1.0f + s.brightness * 3.1f + s.inharmonicity * 5.7f
                      + s.detuneCents * 7.3f + s.bodyCoupling * 11.9f
                      + s.stringGauge * 13.7f + static_cast<float>(s.instrument) * 17.0f
                      + (s.twelveString ? 19.0f : 0.0f);
        if (h != sympathyHash_) {
            sympathyHash_ = h;
            sympathyDirty_ = true;
        }

        if (sympathyDirty_) {
            for (int c = 0; c < numStrings_; ++c) startSympatheticString(c, s);
            sympathyDirty_ = false;
        }

        sympathyMatrix_.setGains(body_, openHz_, numStrings_, s.sympathy);
    }

    // Port of startNote().
    void startNote(int midiNote, float velocity, int channel, const StringerEngineSettings& s) noexcept
    {
        const auto assignment = fretboard_.assign(midiNote, forme::AssignMode::automatic, lastFret_);
        if (assignment.fret < 0) return; // out of range for this instrument

        const float glideS = std::clamp(s.glideSecs, 0.0f, 2.0f);
        // Legato slide per-string: retarget active voice on same string
        // instead of re-plucking.
        if (glideS > 0.001f && s.articulation == 0) {
            for (int i = 0; i < kMaxVoices; ++i) {
                auto& lv = voices_[static_cast<std::size_t>(i)];
                if (lv.isActive() && lv.held &&
                    lv.stringIdx == assignment.stringIdx) {
                    const float newFreq = static_cast<float>(
                        openHz_[static_cast<std::size_t>(assignment.stringIdx)] *
                        std::pow(2.0, static_cast<double>(assignment.fret) / 12.0));
                    const float velCurve = std::pow(
                        std::clamp(velocity, 0.01f, 1.0f), 0.6f + 1.6f * s.velocityCurve);
                    lv.midi = midiNote; lv.fret = assignment.fret; lv.channel = channel;
                    lv.str.retarget(newFreq,
                                    std::clamp(s.pluckForce * (0.35f + 0.85f * velCurve), 0.0f, 1.0f),
                                    glideS);
                    if (lv.paired)
                        lv.partner.retarget(
                            newFreq * std::pow(2.0f, lv.partnerDetuneCents / 1200.0f),
                            std::clamp(s.pluckForce * (0.35f + 0.85f * velCurve), 0.0f, 1.0f) * 0.95f,
                            glideS);
                    lastFret_[static_cast<std::size_t>(assignment.stringIdx)] = assignment.fret;
                    return;
                }
            }
        }

        // Find a free voice, otherwise steal the oldest.
        int slot = -1;
        int oldest = 1 << 30;
        for (int i = 0; i < kMaxVoices; ++i) {
            if (!voices_[static_cast<std::size_t>(i)].isActive()) { slot = i; break; }
            if (voices_[static_cast<std::size_t>(i)].startOrder < oldest) {
                oldest = voices_[static_cast<std::size_t>(i)].startOrder;
                slot = i;
            }
        }
        if (slot < 0) slot = 0;

        auto& v = voices_[static_cast<std::size_t>(slot)];

        forme::StringSetup setup;
        setup.freq = static_cast<float>(
            openHz_[static_cast<std::size_t>(assignment.stringIdx)] *
            std::pow(2.0, static_cast<double>(assignment.fret) / 12.0));

        // Setup tolerance: this string's static tuning / level / brightness
        // trim, seeded per string so it is repeatable.
        const auto trim = forme::stringTrim(s.instrument, assignment.stringIdx,
                                           s.tuningPreset, s.stringGauge, s.humanize);
        setup.tuningCents = trim.cents;
        setup.outputTrim = trim.level;
        setup.brightnessTrim = trim.brightness;

        const float velCurve = std::pow(std::clamp(velocity, 0.01f, 1.0f),
                                       0.6f + 1.6f * s.velocityCurve);

        setup.brightness = std::clamp(s.brightness * (0.55f + 0.6f * velCurve), 0.02f, 0.95f);
        setup.t60 = std::max(0.08f, s.t60 * (0.45f + 0.7f * velCurve));
        setup.inharmonicity = std::clamp(s.inharmonicity, 0.0f, 1.0f);
        setup.detuneCents = s.detuneCents;
        setup.fretNoise = std::clamp(s.fretNoise, 0.0f, 1.0f);
        setup.pickTransient = std::clamp(s.pickTransient * (0.55f + 0.55f * velCurve), 0.0f, 1.0f);
        setup.excitationShape = std::clamp(s.excitationShape, 0.0f, 1.0f);
        setup.glideSecs = std::clamp(s.glideSecs, 0.0f, 2.0f);

        // Fretted physics: a shorter speaking length loses energy a little
        // faster.
        const float fretNorm = std::clamp(static_cast<float>(assignment.fret) / 22.0f, 0.0f, 1.0f);
        setup.targetB = forme::stringInharmonicity(s.instrument, assignment.stringIdx,
                                                  setup.freq, setup.inharmonicity);
        setup.t60 = std::max(0.06f, setup.t60 * (1.0f - 0.16f * fretNorm));
        setup.force = std::clamp(s.pluckForce * (0.35f + 0.85f * velCurve), 0.0f, 1.0f);
        setup.dispersionStages = s.dispersionStages;
        setup.extraDamping = 0.0f;
        setup.harmonicBias = 0.0f;

        // Position and force wobble: bounded, seeded, so offline renders repeat.
        float pos = s.pluckPos;
        if (s.humanize > 0.0f) {
            voiceSeed_ = voiceSeed_ * 1664525u + 1013904223u;
            const float r = static_cast<float>((voiceSeed_ >> 8) & 0xFFFF) / 65535.0f - 0.5f;
            pos = std::clamp(pos + r * 0.06f * s.humanize, 0.02f, 0.48f);
            setup.force = std::clamp(setup.force * (1.0f + r * 0.12f * s.humanize), 0.0f, 1.0f);
        }
        setup.pluckPos = pos;

        switch (s.articulation) {
        case 1: // palm mute
            setup.extraDamping = 0.55f;
            setup.brightness *= 0.62f;
            setup.t60 *= 0.30f;
            break;
        case 2: // natural harmonic: excite at a node, suppress the fundamental
            setup.pluckPos = 0.5f;
            setup.harmonicBias = 0.65f;
            setup.t60 *= 0.85f;
            break;
        case 3: // dead note
            setup.extraDamping = 0.95f;
            setup.t60 = 0.16f;
            setup.force *= 0.7f;
            break;
        default:
            break;
        }

        // Passive body load: conductance only (see BodyModel::conductanceLoss).
        // Acoustic path only: on the electric instruments Body Coupling is a
        // pickup gain, not a loop.
        if (!s.electric) {
            const float stringHz = setup.freq * std::pow(2.0f, setup.tuningCents / 1200.0f);
            setup.bodyAbsorption = body_.conductanceLoss(
                stringHz, std::clamp(s.bodyCoupling, 0.0f, 1.0f));
        }

        const auto seed = voiceSeed_ + static_cast<std::uint32_t>(midiNote) * 7919u;
        v.str.start(setup, seed);

        // 12-string course: the partner is a second real string on the same
        // course. The primary stays exactly on the setup pitch.
        v.paired = false;
        if (s.twelveString && s.instrument != 2) {
            const auto pair = forme::coursePairing(s.instrument, assignment.stringIdx, 1);
            if (pair.paired) {
                forme::StringSetup ps = setup;
                ps.freq = setup.freq * std::pow(2.0f, static_cast<float>(pair.semitones) / 12.0f);
                ps.tuningCents = setup.tuningCents + pair.cents;
                ps.outputTrim = std::clamp(setup.outputTrim * pair.level, 0.2f, 2.0f);
                ps.targetB = forme::stringInharmonicity(s.instrument, pair.bStringIdx,
                                                       ps.freq, setup.inharmonicity);
                if (!s.electric) {
                    const float partnerHz = ps.freq * std::pow(2.0f, ps.tuningCents / 1200.0f);
                    ps.bodyAbsorption = body_.conductanceLoss(
                        partnerHz, std::clamp(s.bodyCoupling, 0.0f, 1.0f));
                }
                v.partner.start(ps, seed ^ 0x85EBCA6Bu);
                v.paired = true;
                v.partnerGain = pair.level;
                v.partnerDetuneCents = static_cast<float>(pair.semitones) * 100.0f + pair.cents;
            }
        }
        if (!v.paired) {
            v.partner.kill();
            v.partnerGain = 1.0f;
            v.partnerDetuneCents = 0.0f;
        }

        v.midi = midiNote;
        v.stringIdx = assignment.stringIdx;
        v.fret = assignment.fret;
        v.channel = channel;
        v.held = true;
        v.vel = velocity;
        v.startOrder = ++noteCounter_;

        // The course's own open string is the one being played, so its
        // sympathetic twin must be silent while the course is held.
        if (assignment.stringIdx >= 0 && assignment.stringIdx < kMaxStrings) {
            courseBusy_[static_cast<std::size_t>(assignment.stringIdx)] = true;
            sympathy_[static_cast<std::size_t>(assignment.stringIdx)].kill();
        }

        lastFret_[static_cast<std::size_t>(assignment.stringIdx)] = assignment.fret;

        for (int k = 0; k < 3; ++k) pickups_[k].prepare(sampleRateHz_);
        circuit_.set(s.tone, s.toneCapUF, sampleRateHz_);
    }

    // Port of handleMidiMessage().
    void handleEvent(const Event& event, const StringerEngineSettings& s) noexcept
    {
        if (event.type == EventType::NoteOn) {
            if (event.note >= 0 && event.note <= 127) {
                if (event.value > 0.0f) {
                    startNote(event.note, std::clamp(event.value, 0.0f, 1.0f), 0, s);
                } else {
                    noteOff(event.note);
                }
            }
        } else if (event.type == EventType::NoteOff) {
            if (event.note >= 0 && event.note <= 127) noteOff(event.note);
        } else if (event.type == EventType::Midi) {
            const int status = event.midi[0] & 0xF0;
            const int data1 = event.midi[1];
            const int data2 = event.midi[2];

            if (status == 0xE0) {
                // Pitch wheel: LSB then MSB, 14-bit centred at 8192.
                setPitchBend((data1 | (data2 << 7)) - 8192, s);
            } else if (status == 0xB0) {
                switch (data1) {
                case 120: // all sound off
                case 123: // all notes off
                    allNotesOff(s);
                    break;
                case 129: // VST3 legacy pitch bend (MSB only)
                    setPitchBend((data2 << 7) - 8192, s);
                    break;
                default:
                    break;
                }
            }
        }
    }

    void noteOff(int midiNote) noexcept
    {
        for (auto& v : voices_) {
            if (v.midi == midiNote && v.held) {
                v.held = false;
                v.str.release(0.4f);
                if (v.paired) v.partner.release(0.4f);
            }
        }
    }

    void allNotesOff(const StringerEngineSettings& s) noexcept
    {
        for (auto& v : voices_) {
            v.held = false;
            v.str.kill();
            v.partner.kill();
            v.paired = false;
            v.midi = -1;
        }
        courseBusy_.fill(false);
        restartFreeSympatheticStrings(s);
    }

    void setPitchBend(int centred14, const StringerEngineSettings& s) noexcept
    {
        const float norm = static_cast<float>(centred14) / 8192.0f;
        pitchBendSemis_ = norm * s.bendRange;
        for (auto& v : voices_) {
            if (v.isActive()) {
                v.str.setBend(pitchBendSemis_);
                if (v.paired) v.partner.setBend(pitchBendSemis_);
            }
        }
    }

    // Port of renderChunk().
    void renderChunk(float* left, float* right, int start, int num,
                     const StringerEngineSettings& s) noexcept
    {
        if (num <= 0) return;

        // Sensing positions along the string, measured from the bridge.
        float taps[3]{0.0f, 0.0f, 0.0f};
        bool usePickup[3]{false, false, false};
        int numTaps = 0;

        if (s.instrument == 1) {
            taps[0] = 0.075f; taps[1] = 0.225f; taps[2] = 0.385f;
            numTaps = 3;
            switch (s.selector) {
            case 0: usePickup[0] = true; break;
            case 1: usePickup[0] = usePickup[1] = true; break;
            case 2: usePickup[1] = true; break;
            case 3: usePickup[1] = usePickup[2] = true; break;
            default: usePickup[2] = true; break;
            }
        } else if (s.instrument == 2) {
            taps[0] = 0.19f; taps[1] = 0.31f;
            numTaps = 2;
            usePickup[0] = usePickup[1] = true;
        }

        // Cable + amp loading.
        const float potOhm = (s.instrument == 2) ? 500.0e3f : 250.0e3f;
        const float volPot = std::clamp(s.volume, 0.04f, 1.0f);
        const float loadOhm = 1.0f / (1.0f / 1.0e6f + 1.0f / (potOhm * volPot));
        const float seriesOhm = 0.25f * potOhm * (1.0f - volPot);

        for (int k = 0; k < 3; ++k)
            if (usePickup[k])
                pickups_[k].set(s.pickupHeight, s.inductance, s.cable, 1.0f, s.bodyCoupling,
                                loadOhm, seriesOhm);

        // Amplifier / output stage, configured once per block. The output trim
        // is applied *into* the amp, so a hotter output drives the transformer
        // harder (and clips at the rails) instead of just scaling the buffer.
        if (s.electric) {
            const float hot = 0.55f + 0.9f * std::clamp(s.pickupHeight, 0.0f, 1.0f);
            const float drive = std::clamp(0.16f + 0.50f * s.volume * hot
                                            * (0.55f + 0.45f * s.inductance),
                                          0.0f, 1.0f);
            ampElectric_.setStage(1.45f * s.outputGain, drive, 0.55f + 0.40f * s.volume);
        } else {
            // Acoustic capture path: a clean valve DI, so barely any drive.
            ampAcoustic_.setStage(0.85f * s.outputGain, 0.08f, 0.88f);
        }

        circuit_.set(s.tone, s.toneCapUF, sampleRateHz_);
        body_.setProfile(s.instrument, s.bodyRes, s.bodyQ, s.air, s.bodyModes);

        for (auto& v : voices_)
            if (v.isActive()) {
                v.str.updateBend();
                if (v.paired) v.partner.updateBend();
            }

        const float distance = 0.05f + 0.45f * std::clamp(s.micDistance, 0.0f, 1.0f);
        const float micDelaySamples = std::clamp(
            distance / 343.0f * static_cast<float>(sampleRateHz_),
            1.0f, static_cast<float>(kDelaySize) - 8.0f);

        // Sympathetic bus: hBus[c] is the horizontal wave variable of course c
        // from the *previous* sample, so the H -> V map is feed-forward.
        std::array<float, kMaxStrings> hBus{};
        for (int c = 0; c < kMaxStrings; ++c)
            if (sympathyActive_ && c < numStrings_ && !courseBusy_[static_cast<std::size_t>(c)])
                hBus[static_cast<std::size_t>(c)] += sympathy_[static_cast<std::size_t>(c)].horizontalOut();

        for (auto& v : voices_)
            if (v.isActive() && v.stringIdx >= 0 && v.stringIdx < kMaxStrings) {
                float h = v.str.horizontalOut();
                if (v.paired) h += v.partner.horizontalOut();
                hBus[static_cast<std::size_t>(v.stringIdx)] += h;
            }

        for (int i = 0; i < num; ++i) {
            // Bridge force proxy: the string slope at the saddle drives the body.
            float bridgeIn = 0.0f;
            float sensed[3]{0.0f, 0.0f, 0.0f};

            // One sample of the coupling matrix (H -> V only, so it cannot add
            // energy to the plane that produced its input).
            for (int c = 0; c < kMaxStrings; ++c)
                sympathyMatrix_.setHorizontal(c, hBus[static_cast<std::size_t>(c)]);
            sympathyMatrix_.computeInputs();

            for (auto& v : voices_) {
                if (!v.isActive()) continue;

                const float vin = (v.stringIdx >= 0 && v.stringIdx < kMaxStrings)
                                      ? sympathyMatrix_.verticalInput(v.stringIdx)
                                      : 0.0f;

                // The played string's own horizontal output is excluded from
                // its own vertical input.
                float ownH = v.str.horizontalOut();
                if (v.paired) ownH += v.partner.horizontalOut();
                const float vinSelf = (v.stringIdx >= 0 && v.stringIdx < kMaxStrings)
                                          ? vin - sympathyMatrix_.gain(v.stringIdx, v.stringIdx) * ownH
                                          : vin;

                v.str.tick(vinSelf, 0.0f);
                if (v.paired) v.partner.tick(vinSelf, 0.0f);

                // The pick impulse is a bridge force as well.
                bridgeIn += v.str.sense(0.055f) + v.str.clickOut();
                for (int k = 0; k < numTaps; ++k) sensed[k] += v.str.sense(taps[k]);

                if (v.paired) {
                    const float pg = v.partnerGain;
                    bridgeIn += (v.partner.sense(0.055f) + v.partner.clickOut()) * pg;
                    for (int k = 0; k < numTaps; ++k)
                        sensed[k] += v.partner.sense(taps[k]) * pg;
                }
            }

            // The sympathetic strings themselves.
            if (sympathyActive_) {
                for (int c = 0; c < numStrings_ && c < kMaxStrings; ++c) {
                    if (courseBusy_[static_cast<std::size_t>(c)]) continue;

                    sympathy_[static_cast<std::size_t>(c)].tick(
                        sympathyMatrix_.verticalInput(c), 0.0f);
                    const float symOut =
                        sympathy_[static_cast<std::size_t>(c)].sense(0.055f) * kSympathyOut;
                    bridgeIn += symOut;
                    for (int k = 0; k < numTaps; ++k)
                        sensed[k] += sympathy_[static_cast<std::size_t>(c)].sense(taps[k]) * kSympathyOut;
                }
            }

            // Publish this sample's horizontal wave variables for the next sample.
            for (int c = 0; c < kMaxStrings; ++c) hBus[static_cast<std::size_t>(c)] = 0.0f;
            if (sympathyActive_)
                for (int c = 0; c < numStrings_ && c < kMaxStrings; ++c)
                    if (!courseBusy_[static_cast<std::size_t>(c)])
                        hBus[static_cast<std::size_t>(c)] +=
                            sympathy_[static_cast<std::size_t>(c)].horizontalOut();
            for (auto& v : voices_)
                if (v.isActive() && v.stringIdx >= 0 && v.stringIdx < kMaxStrings) {
                    float h = v.str.horizontalOut();
                    if (v.paired) h += v.partner.horizontalOut();
                    hBus[static_cast<std::size_t>(v.stringIdx)] += h;
                }

            float oL = 0.0f, oR = 0.0f;

            if (!s.electric) {
                const float capture = body_.process(bridgeIn);
                micDelay_.write(capture);
                const float direct = micDelay_.read(micDelaySamples);

                // Capture perspective: a tilt around the body, plus distance damping.
                float tilt = 0.0f;
                switch (s.micPos) {
                case 0: tilt = -0.55f; break;   // soundhole: low-mid weight
                case 1: tilt = 0.35f; break;    // bridge: brighter
                case 2: tilt = -0.25f; break;   // neck: softer
                default: tilt = 0.0f; break;    // stereo body
                }

                const float low = micTone_.lp(direct, 0.22f);
                const float distDamp = 1.0f - 0.45f * std::clamp(s.micDistance, 0.0f, 1.0f);
                const float mono = (direct + (direct - low) * tilt) * distDamp;

                if (right != nullptr) {
                    // Stereo width comes from the two capture points, not a widener.
                    const float side = (s.micPos == 3)
                        ? micDelay_.read(micDelaySamples * 1.12f) * 0.55f * s.width
                        : direct * 0.04f * s.width;
                    oL = mono - side;
                    oR = mono + side;
                } else {
                    oL = oR = mono;
                }
            } else {
                float sum = 0.0f;
                int used = 0;
                for (int k = 0; k < 3; ++k)
                    if (usePickup[k]) {
                        sum += pickups_[k].process(sensed[k]);
                        ++used;
                    }
                if (used > 1) sum /= static_cast<float>(used);
                oL = oR = circuit_.process(sum, s.volume) * 2.4f;
            }

            // Amplifier: valve stage, coupling cap, sagging supply, VCA, output
            // transformer.
            float aL = 0.0f, aR = 0.0f;
            if (s.electric) ampElectric_.process(oL, oR, aL, aR);
            else            ampAcoustic_.process(oL, oR, aL, aR);

            aL = rumbleL_.process(aL);
            aR = rumbleR_.process(aR);

            left[start + i] += aL;
            if (right != nullptr) right[start + i] += aR;
        }
    }

    // -----------------------------------------------------------------------
    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterL_ = kInvalidMeter;
    MeterIndex meterR_ = kInvalidMeter;
    MeterIndex meterVoices_ = kInvalidMeter;
    MeterIndex meterClip_ = kInvalidMeter;
    MeterIndex meterCpu_ = kInvalidMeter;
    Scope scope_;
    ResponseCurve response_;
    float responseHash_ = -1.0f;
    std::array<std::atomic<float>, kNumParams> targets_{};

    std::atomic<int> currentProgram_{0};
    std::atomic<bool> presetModified_{false};
    std::atomic<bool> presetLoading_{false};
    std::atomic<int> clipCount_{0};

    std::array<std::atomic<int>, kMaxVoices> noteString_{};
    std::array<std::atomic<int>, kMaxVoices> noteFret_{};

    // ---- engine state (stringer/src/PluginProcessor.h) ----
    std::array<Voice, kMaxVoices> voices_;
    std::array<int, kMaxStrings> lastFret_{-1, -1, -1, -1, -1, -1};

    // Sympathetic strings.
    std::array<forme::StringVoice, kMaxStrings> sympathy_;
    forme::SympatheticCoupling sympathyMatrix_;
    std::array<bool, kMaxStrings> courseBusy_{false, false, false, false, false, false};
    bool sympathyActive_ = false;
    bool sympathyDirty_ = true;
    float sympathyHash_ = -1.0f;
    std::array<double, kMaxStrings> lastSymOpen_{};

    int numStrings_ = 6;
    int noteCounter_ = 0;
    float pitchBendSemis_ = 0.0f;
    double sampleRate_ = kDefaultSampleRate;
    double sampleRateHz_ = 48000.0;

    forme::Fretboard fretboard_;
    forme::BodyModel body_;
    forme::DispersionBank dispersion_;
    forme::PickupModel pickups_[3];
    forme::PassiveCircuit circuit_;
    forme::DelayLine micDelay_;
    forme::OnePole micTone_;
    forme::OnePole acousticDistance_;

    // Amplifier + output transformer, one per instrument path.
    forme::AnalogAmpStage ampElectric_, ampAcoustic_;

    // Output rumble guard: the reference carries ~0.03% below 80 Hz; a
    // 2nd-order 48 Hz high-pass removes inaudible sub without touching the
    // low-E fundamental (82 Hz).
    HighPassBiquad rumbleL_, rumbleR_;

    std::array<double, kMaxStrings> openHz_{};
    std::uint32_t voiceSeed_ = 0x1234567u;

    float peakL_ = 0.0f, peakR_ = 0.0f;
    float cpuLoad_ = 0.0f;
};

} // namespace opk::plugins
