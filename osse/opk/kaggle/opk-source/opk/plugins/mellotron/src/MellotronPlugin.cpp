// Mellotron on OPK: plugin shell implementation.
//
// Ported from `E:\VST PLUGINS\Mellotron\plugin\src\PluginProcessor.cpp`
// (APVTS layout, process loop, JSON state, preset files, WebView bridge) and
// the editor's factory preset table (`ui/src/App.tsx` `PRESETS`).
//
// No JUCE code is copied: the JUCE plugin is the behavioural reference.

#include "MellotronPlugin.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>
#include <utility>

namespace opk::plugins {
namespace {

struct PresetValue {
    int param;
    float value;
};

struct FactoryPreset {
    const char* name;
    const PresetValue* values;
    int count;
};

#define MELLOTRON_PV(p, v) \
    { MellotronPlugin::p, v }

// Mellotron UI PRESETS (name, group dropped, patch). Every entry is applied on
// top of the parameter defaults, exactly like applyPreset()'s
// `{...defaultState, ...patch}`.
constexpr PresetValue kThreeViolinsClassic[] = {
    MELLOTRON_PV(kRack, 0),       MELLOTRON_PV(kMixA, 1.0f),      MELLOTRON_PV(kMixB, 0.25f),
    MELLOTRON_PV(kMixC, 0.0f),    MELLOTRON_PV(kTone, 0.62f),     MELLOTRON_PV(kWow, 0.12f),
    MELLOTRON_PV(kFlutter, 0.08f), MELLOTRON_PV(kTapeWear, 0.18f), MELLOTRON_PV(kMechanics, 0.12f),
    MELLOTRON_PV(kAttack, 18.0f), MELLOTRON_PV(kRelease, 260.0f), MELLOTRON_PV(kPitch, 0.0f),
};

constexpr PresetValue kSlowStringSwell[] = {
    MELLOTRON_PV(kRack, 0),       MELLOTRON_PV(kMixA, 0.9f),      MELLOTRON_PV(kMixB, 0.45f),
    MELLOTRON_PV(kMixC, 0.1f),    MELLOTRON_PV(kTone, 0.5f),      MELLOTRON_PV(kWow, 0.16f),
    MELLOTRON_PV(kFlutter, 0.1f), MELLOTRON_PV(kTapeWear, 0.22f), MELLOTRON_PV(kMechanics, 0.1f),
    MELLOTRON_PV(kAttack, 220.0f), MELLOTRON_PV(kRelease, 900.0f), MELLOTRON_PV(kPitch, 0.0f),
};

constexpr PresetValue kCelloSolo[] = {
    MELLOTRON_PV(kRack, 1),        MELLOTRON_PV(kMixA, 1.0f),      MELLOTRON_PV(kMixB, 0.0f),
    MELLOTRON_PV(kMixC, 0.0f),     MELLOTRON_PV(kTone, 0.55f),     MELLOTRON_PV(kWow, 0.14f),
    MELLOTRON_PV(kFlutter, 0.09f), MELLOTRON_PV(kTapeWear, 0.2f),  MELLOTRON_PV(kMechanics, 0.14f),
    MELLOTRON_PV(kAttack, 30.0f),  MELLOTRON_PV(kRelease, 380.0f), MELLOTRON_PV(kPitch, 0.0f),
};

constexpr PresetValue kStrawberryFlute[] = {
    MELLOTRON_PV(kRack, 2),        MELLOTRON_PV(kMixA, 1.0f),      MELLOTRON_PV(kMixB, 0.0f),
    MELLOTRON_PV(kMixC, 0.15f),    MELLOTRON_PV(kTone, 0.7f),      MELLOTRON_PV(kWow, 0.18f),
    MELLOTRON_PV(kFlutter, 0.1f),  MELLOTRON_PV(kTapeWear, 0.22f), MELLOTRON_PV(kMechanics, 0.1f),
    MELLOTRON_PV(kAttack, 25.0f),  MELLOTRON_PV(kRelease, 320.0f), MELLOTRON_PV(kPitch, 0.0f),
};

constexpr PresetValue kWoodwindEnsemble[] = {
    MELLOTRON_PV(kRack, 7),        MELLOTRON_PV(kMixA, 0.8f),      MELLOTRON_PV(kMixB, 0.7f),
    MELLOTRON_PV(kMixC, 0.25f),    MELLOTRON_PV(kTone, 0.64f),     MELLOTRON_PV(kWow, 0.13f),
    MELLOTRON_PV(kFlutter, 0.09f), MELLOTRON_PV(kTapeWear, 0.16f), MELLOTRON_PV(kMechanics, 0.1f),
    MELLOTRON_PV(kAttack, 20.0f),  MELLOTRON_PV(kRelease, 280.0f), MELLOTRON_PV(kPitch, 0.0f),
};

constexpr PresetValue kChoirOfTheBlackTape[] = {
    MELLOTRON_PV(kRack, 3),        MELLOTRON_PV(kMixA, 0.9f),      MELLOTRON_PV(kMixB, 0.4f),
    MELLOTRON_PV(kMixC, 0.2f),     MELLOTRON_PV(kTone, 0.58f),     MELLOTRON_PV(kWow, 0.2f),
    MELLOTRON_PV(kFlutter, 0.12f), MELLOTRON_PV(kTapeWear, 0.25f), MELLOTRON_PV(kMechanics, 0.18f),
    MELLOTRON_PV(kAttack, 40.0f),  MELLOTRON_PV(kRelease, 450.0f), MELLOTRON_PV(kPitch, 0.0f),
};

constexpr PresetValue kHauntedChoir[] = {
    MELLOTRON_PV(kRack, 3),        MELLOTRON_PV(kMixA, 0.6f),      MELLOTRON_PV(kMixB, 0.8f),
    MELLOTRON_PV(kMixC, 0.5f),     MELLOTRON_PV(kTone, 0.42f),     MELLOTRON_PV(kWow, 0.32f),
    MELLOTRON_PV(kFlutter, 0.2f),  MELLOTRON_PV(kTapeWear, 0.45f), MELLOTRON_PV(kMechanics, 0.28f),
    MELLOTRON_PV(kAttack, 90.0f),  MELLOTRON_PV(kRelease, 900.0f), MELLOTRON_PV(kPitch, -0.04f),
};

constexpr PresetValue kBrassSection[] = {
    MELLOTRON_PV(kRack, 5),        MELLOTRON_PV(kMixA, 1.0f),      MELLOTRON_PV(kMixB, 0.35f),
    MELLOTRON_PV(kMixC, 0.1f),     MELLOTRON_PV(kTone, 0.72f),     MELLOTRON_PV(kWow, 0.1f),
    MELLOTRON_PV(kFlutter, 0.07f), MELLOTRON_PV(kTapeWear, 0.15f), MELLOTRON_PV(kMechanics, 0.08f),
    MELLOTRON_PV(kAttack, 12.0f),  MELLOTRON_PV(kRelease, 220.0f), MELLOTRON_PV(kPitch, 0.0f),
};

constexpr PresetValue kM300BrassDark[] = {
    MELLOTRON_PV(kRack, 4),        MELLOTRON_PV(kMixA, 1.0f),      MELLOTRON_PV(kMixB, 0.2f),
    MELLOTRON_PV(kMixC, 0.0f),     MELLOTRON_PV(kTone, 0.48f),     MELLOTRON_PV(kWow, 0.18f),
    MELLOTRON_PV(kFlutter, 0.1f),  MELLOTRON_PV(kTapeWear, 0.3f),  MELLOTRON_PV(kMechanics, 0.16f),
    MELLOTRON_PV(kAttack, 18.0f),  MELLOTRON_PV(kRelease, 300.0f), MELLOTRON_PV(kPitch, -0.02f),
};

constexpr PresetValue kHauntedStrings[] = {
    MELLOTRON_PV(kRack, 6),        MELLOTRON_PV(kMixA, 0.7f),      MELLOTRON_PV(kMixB, 0.8f),
    MELLOTRON_PV(kMixC, 0.35f),    MELLOTRON_PV(kTone, 0.45f),     MELLOTRON_PV(kWow, 0.35f),
    MELLOTRON_PV(kFlutter, 0.2f),  MELLOTRON_PV(kTapeWear, 0.45f), MELLOTRON_PV(kMechanics, 0.28f),
    MELLOTRON_PV(kAttack, 60.0f),  MELLOTRON_PV(kRelease, 700.0f), MELLOTRON_PV(kPitch, -0.05f),
};

constexpr PresetValue kWornTapeHybrid[] = {
    MELLOTRON_PV(kRack, 8),        MELLOTRON_PV(kMixA, 0.6f),      MELLOTRON_PV(kMixB, 0.9f),
    MELLOTRON_PV(kMixC, 0.7f),     MELLOTRON_PV(kTone, 0.38f),     MELLOTRON_PV(kWow, 0.4f),
    MELLOTRON_PV(kFlutter, 0.22f), MELLOTRON_PV(kTapeWear, 0.55f), MELLOTRON_PV(kMechanics, 0.35f),
    MELLOTRON_PV(kAttack, 35.0f),  MELLOTRON_PV(kRelease, 520.0f), MELLOTRON_PV(kPitch, -0.08f),
};

constexpr PresetValue kM300BShimmer[] = {
    MELLOTRON_PV(kRack, 9),        MELLOTRON_PV(kMixA, 0.5f),       MELLOTRON_PV(kMixB, 0.4f),
    MELLOTRON_PV(kMixC, 1.0f),     MELLOTRON_PV(kTone, 0.78f),      MELLOTRON_PV(kWow, 0.1f),
    MELLOTRON_PV(kFlutter, 0.06f), MELLOTRON_PV(kTapeWear, 0.12f),  MELLOTRON_PV(kMechanics, 0.06f),
    MELLOTRON_PV(kAttack, 10.0f),  MELLOTRON_PV(kRelease, 260.0f),  MELLOTRON_PV(kPitch, 0.02f),
    MELLOTRON_PV(kSpread, 0.6f),   MELLOTRON_PV(kDetune, 0.12f),    MELLOTRON_PV(kReverbMix, 0.28f),
};

constexpr PresetValue kWideCinemaStrings[] = {
    MELLOTRON_PV(kRack, 6),        MELLOTRON_PV(kMixA, 0.9f),       MELLOTRON_PV(kMixB, 0.7f),
    MELLOTRON_PV(kMixC, 0.55f),    MELLOTRON_PV(kTone, 0.6f),       MELLOTRON_PV(kWow, 0.14f),
    MELLOTRON_PV(kFlutter, 0.09f), MELLOTRON_PV(kTapeWear, 0.2f),   MELLOTRON_PV(kMechanics, 0.1f),
    MELLOTRON_PV(kAttack, 35.0f),  MELLOTRON_PV(kRelease, 900.0f),  MELLOTRON_PV(kPitch, 0.0f),
    MELLOTRON_PV(kSpread, 0.85f),  MELLOTRON_PV(kDetune, 0.18f),    MELLOTRON_PV(kDrive, 0.2f),
    MELLOTRON_PV(kReverbMix, 0.26f), MELLOTRON_PV(kReverbSize, 0.72f),
};

constexpr PresetValue kTapeCathedralChoir[] = {
    MELLOTRON_PV(kRack, 3),        MELLOTRON_PV(kMixA, 0.8f),       MELLOTRON_PV(kMixB, 0.65f),
    MELLOTRON_PV(kMixC, 0.5f),     MELLOTRON_PV(kTone, 0.52f),      MELLOTRON_PV(kWow, 0.22f),
    MELLOTRON_PV(kFlutter, 0.14f), MELLOTRON_PV(kTapeWear, 0.28f),  MELLOTRON_PV(kMechanics, 0.14f),
    MELLOTRON_PV(kAttack, 80.0f),  MELLOTRON_PV(kRelease, 1400.0f), MELLOTRON_PV(kPitch, -0.01f),
    MELLOTRON_PV(kSpread, 0.75f),  MELLOTRON_PV(kDetune, 0.14f),    MELLOTRON_PV(kDrive, 0.12f),
    MELLOTRON_PV(kReverbMix, 0.34f), MELLOTRON_PV(kReverbSize, 0.82f),
};

#undef MELLOTRON_PV

template <std::size_t N>
constexpr int presetCount(const PresetValue (&)[N]) {
    return static_cast<int>(N);
}

constexpr FactoryPreset kFactoryPresets[] = {
    {"3 Violins Classic", kThreeViolinsClassic, presetCount(kThreeViolinsClassic)},
    {"Slow String Swell", kSlowStringSwell, presetCount(kSlowStringSwell)},
    {"Cello Solo", kCelloSolo, presetCount(kCelloSolo)},
    {"Strawberry Flute", kStrawberryFlute, presetCount(kStrawberryFlute)},
    {"Woodwind Ensemble", kWoodwindEnsemble, presetCount(kWoodwindEnsemble)},
    {"Choir of the Black Tape", kChoirOfTheBlackTape, presetCount(kChoirOfTheBlackTape)},
    {"Haunted Choir", kHauntedChoir, presetCount(kHauntedChoir)},
    {"Brass Section", kBrassSection, presetCount(kBrassSection)},
    {"M300 Brass Dark", kM300BrassDark, presetCount(kM300BrassDark)},
    {"Haunted Strings", kHauntedStrings, presetCount(kHauntedStrings)},
    {"Worn Tape Hybrid", kWornTapeHybrid, presetCount(kWornTapeHybrid)},
    {"M300B Shimmer", kM300BShimmer, presetCount(kM300BShimmer)},
    {"Wide Cinema Strings", kWideCinemaStrings, presetCount(kWideCinemaStrings)},
    {"Tape Cathedral Choir", kTapeCathedralChoir, presetCount(kTapeCathedralChoir)},
};

void appendJsonString(std::string& out, std::string_view text) {
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(c));
                out += buffer;
            } else {
                out += c;
            }
            break;
        }
    }
}

} // namespace

MellotronPlugin::MellotronPlugin() noexcept {
    static_assert(opk::generated::kMellotronParams.size() == kNumParams,
                  "params.json and the Param enum are out of sync");
    opk::generated::registerMellotronParams(params_);
    opk::generated::registerMellotronMeters(meters_);
    meterL_ = meters_.find("out.l");
    meterR_ = meters_.find("out.r");
    for (int i = 0; i < kNumParams; ++i) {
        targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                    std::memory_order_relaxed);
    }
}

const PluginInfo& MellotronPlugin::info() const noexcept {
    static const PluginInfo kInfo{opk::generated::kPluginName,
                                  opk::generated::kPluginVendor,
                                  opk::generated::kPluginVersion,
                                  opk::generated::kPluginUniqueId,
                                  true};
    return kInfo;
}

// --------------------------------------------------------------- lifecycle --

void MellotronPlugin::prepare(const PrepareContext& context) {
    sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
    engine_.prepare(sampleRate_);
    racksSeen_ = nullptr;
}

void MellotronPlugin::reset() {
    engine_.reset();
    for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
    scope_.clear();
}

// ----------------------------------------------------------------- process --

MellotronEngine::Params MellotronPlugin::snapshot() const noexcept {
    MellotronEngine::Params params;
    params.rackIndex = static_cast<int>(std::lround(raw(kRack)));
    params.mixA = raw(kMixA);
    params.mixB = raw(kMixB);
    params.mixC = raw(kMixC);
    params.tone = raw(kTone);
    params.volume = raw(kVolume);
    params.pitch = raw(kPitch);
    params.wow = raw(kWow);
    params.flutter = raw(kFlutter);
    params.attackMs = raw(kAttack);
    params.releaseMs = raw(kRelease);
    params.tapeWear = raw(kTapeWear);
    params.mechanics = raw(kMechanics);
    params.spread = raw(kSpread);
    params.detune = raw(kDetune);
    params.drive = raw(kDrive);
    params.reverbMix = raw(kReverbMix);
    params.reverbSize = raw(kReverbSize);
    params.velocityAmt = raw(kVelocityAmt);
    params.halfSpeed = raw(kHalfSpeed) >= 0.5f ? 1 : 0;
    return params;
}

OPK_NONBLOCKING void MellotronPlugin::process(const ProcessContext&, const AudioBlock& audio,
                                              std::span<const Event> events) noexcept {
    const rt::ScopedNoDenormals noDenormals;
    if (!audio.valid() || audio.channels[0] == nullptr) return;

    // 1. Parameter automation (normalised events -> plain targets).
    for (const Event& event : events) {
        if (event.type == EventType::ParamValue && event.param >= 0 && event.param < kNumParams) {
            targets_[static_cast<std::size_t>(event.param)].store(
                params_.denormalise(event.param, event.value), std::memory_order_relaxed);
        }
    }

    // 2. A published rack set may have changed under us; voices hold indices
    //    into the old set, so drop them (the reverb tail survives).
    const RackSet* live = liveRacks_.load(std::memory_order_acquire);
    if (live != racksSeen_) {
        racksSeen_ = live;
        engine_.dropVoices();
    }
    const RackSet& racks = live != nullptr ? *live : emptyRacks_;

    // 3. MIDI events (the original handles its whole MidiBuffer before
    //    rendering the block; offsets are kept in the event stream but the
    //    Mellotron engine is block-based).
    const MellotronEngine::Params params = snapshot();
    for (const Event& event : events) {
        switch (event.type) {
        case EventType::NoteOn:
            if (event.note >= 0 && event.note <= 127) {
                engine_.handleEvent(mellotron::EngineEvent::noteOn(event.note, event.value),
                                    racks, params);
            }
            break;
        case EventType::NoteOff:
            if (event.note >= 0 && event.note <= 127) {
                engine_.handleEvent(mellotron::EngineEvent::noteOff(event.note), racks,
                                    params);
            }
            break;
        case EventType::Midi:
            if ((event.midi[0] & 0xF0) == 0xB0 &&
                (event.midi[1] == 120 || event.midi[1] == 123)) { // all sound/notes off
                engine_.handleEvent(mellotron::EngineEvent::allNotesOff(), racks, params);
            }
            break;
        default:
            break;
        }
    }

    // 4. Render.
    float* const left = audio.channels[0];
    float* const right = audio.numChannels > 1 ? audio.channels[1] : nullptr;
    for (int channel = 0; channel < audio.numChannels; ++channel) {
        if (audio.channels[channel] != nullptr) {
            std::fill_n(audio.channels[channel], static_cast<std::size_t>(audio.numFrames), 0.0f);
        }
    }
    engine_.render(left, right, audio.numFrames, racks, params);

    // 5. Scope ring and output meters (dBFS).
    for (int i = 0; i < audio.numFrames; ++i) {
        scope_.write(left[i], right != nullptr ? right[i] : left[i]);
    }
    meters_.setValue(meterL_, 20.0f * std::log10(std::max(engine_.meterL(), 1e-6f)));
    meters_.setValue(meterR_, 20.0f * std::log10(std::max(engine_.meterR(), 1e-6f)));
}

// ------------------------------------------------------------------ params --

void MellotronPlugin::paramChanged(ParamIndex index, float plainValue) noexcept {
    if (index >= 0 && index < kNumParams) {
        targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(plainValue),
                                                       std::memory_order_relaxed);
    }
}

float MellotronPlugin::paramValue(ParamIndex index) const noexcept {
    if (index < 0 || index >= kNumParams) return 0.0f;
    return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
}

void MellotronPlugin::setTarget(Param param, float value) noexcept {
    targets_[static_cast<std::size_t>(param)].store(
        params_.info(static_cast<ParamIndex>(param)).clamp(value), std::memory_order_relaxed);
}

// ------------------------------------------------------------------- state --

void MellotronPlugin::saveState(StateWriter& writer) const {
    writer.writeU32(0x314C454Du); // "MEL1"
    writer.writeU32(1);
    writer.writeU32(static_cast<std::uint32_t>(kNumParams));
    for (int i = 0; i < kNumParams; ++i) {
        writer.writeU64(params_.stableId(i));
        writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
    }
    writer.writeString(lastSamplePath_);
}

bool MellotronPlugin::loadState(StateReader& reader) {
    std::uint32_t first = 0;
    if (!reader.readU32(first)) return false;

    std::uint32_t count = 0;
    if (first == 0x314C454Du) {
        std::uint32_t version = 0;
        if (!reader.readU32(version)) return false;
        if (version > 1) return false;
        if (!reader.readU32(count)) return false;
    } else {
        // Legacy payload: count first.
        count = first;
    }
    if (count > static_cast<std::uint32_t>(kMaxParams)) return false;

    for (std::uint32_t n = 0; n < count; ++n) {
        std::uint64_t id = 0;
        float value = 0.0f;
        if (!reader.readU64(id) || !reader.readF32(value)) return false;
        const ParamIndex index = params_.find(id);
        if (index != kInvalidParam) {
            targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(value),
                                                           std::memory_order_relaxed);
        }
    }

    // Optional sample-library path: reload it so a reopened project finds the
    // tapes again (the sample bytes themselves are never in the state).
    if (reader.remaining() >= 4) {
        std::string_view path;
        if (!reader.readString(path)) return false;
        const std::string folder(path);
        if (!folder.empty()) {
            std::error_code ec;
            if (std::filesystem::is_directory(folder, ec)) loadSamplesFromPath(folder);
        }
    }
    return true;
}

// ---------------------------------------------------------------- programs --

int MellotronPlugin::numPrograms() const {
    return static_cast<int>(std::size(kFactoryPresets));
}

const char* MellotronPlugin::programName(int index) const {
    if (index < 0 || index >= numPrograms()) return nullptr;
    return kFactoryPresets[static_cast<std::size_t>(index)].name;
}

void MellotronPlugin::setProgram(int index) {
    if (index < 0 || index >= numPrograms()) return;
    currentProgram_ = index;

    // Deterministic recall: untouched parameters return to their defaults.
    // Like the original applyPreset(), the current volume is preserved.
    const float volume = raw(kVolume);
    for (int i = 0; i < kNumParams; ++i) {
        setTarget(static_cast<Param>(i), params_.info(i).defaultValue);
    }
    const FactoryPreset& preset = kFactoryPresets[static_cast<std::size_t>(index)];
    for (int n = 0; n < preset.count; ++n) {
        setTarget(static_cast<Param>(preset.values[n].param), preset.values[n].value);
    }
    setTarget(kVolume, volume);
}

// --------------------------------------------------------------- UI bridge --

std::string MellotronPlugin::uiStateJson() {
    std::string out;
    out.reserve(192);
    out += "{\"status\":\"";
    appendJsonString(out, status_);
    out += "\",\"loadedRacks\":";
    out += std::to_string(loadedRackCount());
    out += ",\"samples\":";
    out += std::to_string(sampleCount());
    out += ",\"rack\":";
    out += std::to_string(static_cast<int>(std::lround(raw(kRack))));
    out += ",\"samplePath\":\"";
    appendJsonString(out, lastSamplePath_);
    out += "\"}";
    return out;
}

std::string MellotronPlugin::uiAction(std::string_view actionId, std::string_view payload) {
    const std::string action(actionId);
    const std::string data(payload);

    if (action == "samples.load" && !data.empty()) {
        loadSamplesFromPath(std::filesystem::path(data));
    } else if (action == "samples.autodetect") {
        const std::string base = findDefaultSamplesBase();
        if (base.empty()) {
            status_ = "Mellotron: no sample folder found";
        } else {
            loadRacksFromBase(base);
        }
    } else if (action == "samples.reload") {
        if (!lastSamplePath_.empty()) loadSamplesFromPath(lastSamplePath_);
    } else if (action == "samples.clear") {
        clearRacks();
    } else if (action == "track.a") {
        setTrackMode(0);
    } else if (action == "track.ab") {
        setTrackMode(1);
    } else if (action == "track.b") {
        setTrackMode(2);
    } else if (action == "track.bc") {
        setTrackMode(3);
    } else if (action == "track.c") {
        setTrackMode(4);
    }
    return uiStateJson();
}

// --------------------------------------------------------- sample library --

double MellotronPlugin::nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

void MellotronPlugin::reclaimRacks() {
    const double now = nowMs();
    retiredRacks_.erase(
        std::remove_if(retiredRacks_.begin(), retiredRacks_.end(),
                       [now](const RetiredRack& retired) { return retired.reclaimAtMs <= now; }),
        retiredRacks_.end());
}

void MellotronPlugin::publishRacks(RackSet next) {
    reclaimRacks();
    if (heldRacks_) {
        // The audio thread may still be inside a block that read the old set;
        // two seconds is far longer than any block. The set is freed on this
        // (message) thread, never on the audio thread.
        retiredRacks_.push_back({std::move(heldRacks_), nowMs() + 2000.0});
    }
    heldRacks_ = std::make_unique<RackSet>(std::move(next));
    liveRacks_.store(heldRacks_.get(), std::memory_order_release);
}

bool MellotronPlugin::loadRackFromDir(int rackIndex, const std::filesystem::path& dir) {
    if (rackIndex < 0 || rackIndex >= mellotron::kRackCount) return false;
    std::string status;
    const RackPtr rack = mellotron::loadRackFolder(dir, status);

    RackSet next;
    if (heldRacks_) next = *heldRacks_;
    next.racks[static_cast<std::size_t>(rackIndex)] = rack;
    publishRacks(std::move(next));

    status_ = status;
    if (rack && rack->loaded) lastSamplePath_ = dir.string();
    return rack && rack->loaded;
}

int MellotronPlugin::loadRacksFromBase(const std::filesystem::path& base) {
    RackSet previous;
    if (heldRacks_) previous = *heldRacks_;
    std::string status;
    RackSet next = mellotron::loadRacksFromBase(base, previous, status);
    publishRacks(std::move(next));

    status_ = status;
    lastSamplePath_ = base.string();
    return loadedRackCount();
}

void MellotronPlugin::clearRacks() {
    publishRacks(RackSet{});
    status_ = "Mellotron: no racks loaded";
    lastSamplePath_.clear();
}

int MellotronPlugin::loadedRackCount() const {
    const RackSet* racks = liveRacks_.load(std::memory_order_acquire);
    return racks != nullptr ? racks->loadedCount() : 0;
}

int MellotronPlugin::sampleCount() const {
    const RackSet* racks = liveRacks_.load(std::memory_order_acquire);
    return racks != nullptr ? racks->sampleCount() : 0;
}

void MellotronPlugin::loadSamplesFromPath(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path dir = path;
    if (!std::filesystem::is_directory(dir, ec)) dir = path.parent_path();
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
        status_ = "Mellotron: not a folder: " + path.string();
        return;
    }

    // A base folder holds the ten rack subfolders; anything else is one rack.
    bool isBase = false;
    for (const char* name : mellotron::kRackNames) {
        if (std::filesystem::is_directory(dir / name, ec)) {
            isBase = true;
            break;
        }
    }
    if (isBase) {
        loadRacksFromBase(dir);
        return;
    }

    int rackIndex = mellotron::rackIndexFromName(dir.filename().string());
    if (rackIndex < 0) {
        rackIndex = std::clamp(static_cast<int>(std::lround(raw(kRack))), 0,
                               mellotron::kRackCount - 1);
    }
    loadRackFromDir(rackIndex, dir);
}

void MellotronPlugin::setTrackMode(int mode) {
    static constexpr float kModes[5][3] = {
        {1.0f, 0.0f, 0.0f},  {1.0f, 0.55f, 0.0f}, {0.0f, 1.0f, 0.0f},
        {0.0f, 0.55f, 1.0f}, {0.0f, 0.0f, 1.0f},
    };
    if (mode < 0 || mode > 4) return;
    setTarget(kMixA, kModes[mode][0]);
    setTarget(kMixB, kModes[mode][1]);
    setTarget(kMixC, kModes[mode][2]);
}

std::string MellotronPlugin::findDefaultSamplesBase() const {
    std::vector<std::filesystem::path> candidates;
#if defined(_MSC_VER)
    char* env = nullptr;
    std::size_t envSize = 0;
    if (_dupenv_s(&env, &envSize, "MELLOTRON_SAMPLES_DIR") == 0 && env != nullptr) {
        candidates.emplace_back(env);
        std::free(env);
    }
#else
    if (const char* env = std::getenv("MELLOTRON_SAMPLES_DIR")) candidates.emplace_back(env);
#endif
    // The original's explicit workspace path (resolveMellotronBase()).
    candidates.emplace_back("E:/VST PLUGINS/Mellotron/Mellotron Samples");
    candidates.emplace_back("Mellotron Samples");
    candidates.emplace_back("samples/Mellotron Samples");
    candidates.emplace_back("../Mellotron Samples");
    for (const std::filesystem::path& candidate : candidates) {
        std::error_code ec;
        if (!candidate.empty() && std::filesystem::is_directory(candidate, ec)) {
            return candidate.string();
        }
    }
    return {};
}

} // namespace opk::plugins
