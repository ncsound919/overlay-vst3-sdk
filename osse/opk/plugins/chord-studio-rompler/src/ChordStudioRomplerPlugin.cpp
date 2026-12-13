#include "ChordStudioRomplerPlugin.h"

#include <chrono>

#include "rompler/SamplePlayerVoice.h"

namespace opk::plugins {
namespace {

double nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

std::string toLower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool containsIgnoreCase(const std::string& haystack, const char* needle) {
    return toLower(haystack).find(toLower(needle)) != std::string::npos;
}

std::string fileNameOf(const std::string& path) {
    return std::filesystem::path(path).filename().string();
}

std::string stemOf(const std::string& path) {
    return std::filesystem::path(path).stem().string();
}

bool isChildOfPath(const std::filesystem::path& candidate, const std::filesystem::path& parent) {
    const std::string c = toLower(candidate.string());
    const std::string p = toLower(parent.string());
    if (c.size() <= p.size()) return false;
    return c.compare(0, p.size(), p) == 0 && (c[p.size()] == '\\' || c[p.size()] == '/');
}

std::filesystem::path appDataDir() {
#if defined(_WIN32)
#if defined(_MSC_VER)
    char* appdata = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&appdata, &length, "APPDATA") == 0 && appdata != nullptr) {
        const std::filesystem::path dir = std::filesystem::path(appdata) / "Chord Studio Rompler";
        std::free(appdata);
        return dir;
    }
#else
    if (const char* appdata = std::getenv("APPDATA")) {
        return std::filesystem::path(appdata) / "Chord Studio Rompler";
    }
#endif
#endif
    return std::filesystem::current_path() / "Chord Studio Rompler";
}

void appendEscaped(std::string& out, const std::string& text) {
    for (char c : text) {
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

void appendFloat(std::string& out, float value) {
    char number[32];
    std::snprintf(number, sizeof(number), "%.4f", static_cast<double>(value));
    out += number;
}

const char* const kBandRoles[] = {"keys", "bass", "pads", "lead", "guitar", "strings", "drums",
                                  "percussion"};

struct FactoryPreset {
    const char* name;
    std::vector<std::pair<const char*, float>> params;
};

const std::vector<FactoryPreset>& factoryPresets() {
    static const std::vector<FactoryPreset> presets = {
        {"Init", {}},
        {"Soft Pad",
         {{"volume", 0.82f}, {"attack", 0.35f}, {"decay", 0.6f}, {"sustain", 0.85f},
          {"release", 1.4f}, {"filtertype", 0.f}, {"filtercutoff", 4200.f},
          {"filterreso", 0.8f}, {"filterenvamount", 0.18f}, {"lfo1rate", 0.25f},
          {"lfo1depth", 0.12f}, {"lfo1shape", 0.f}}},
        {"Plucky Filter",
         {{"volume", 0.85f}, {"attack", 0.001f}, {"decay", 0.28f}, {"sustain", 0.25f},
          {"release", 0.18f}, {"filtertype", 0.f}, {"filtercutoff", 900.f},
          {"filterreso", 2.4f}, {"filterenvamount", 0.72f}, {"filterattack", 0.001f},
          {"filterdecay", 0.22f}, {"filtersustain", 0.1f}, {"filterrelease", 0.15f}}},
        {"Grain Cloud",
         {{"volume", 0.78f}, {"attack", 0.6f}, {"decay", 1.0f}, {"sustain", 0.9f},
          {"release", 2.2f}, {"grainsize", 120.f}, {"density", 35.f}, {"spray", 0.45f},
          {"spread", 0.7f}, {"graindrift", 0.25f}, {"filtercutoff", 6500.f},
          {"filterreso", 0.6f}}},
        {"Ambient Loop",
         {{"volume", 0.8f}, {"attack", 0.5f}, {"decay", 0.8f}, {"sustain", 0.95f},
          {"release", 2.8f}, {"loopenabled", 1.f}, {"loopstart", 0.05f}, {"loopend", 0.95f},
          {"crossfade", 0.08f}, {"filtercutoff", 5200.f}, {"filterenvamount", 0.1f},
          {"lfo2rate", 0.18f}, {"lfo2depth", 0.08f}}},
    };
    return presets;
}

} // namespace

ChordStudioRomplerPlugin::ChordStudioRomplerPlugin() noexcept {
    static_assert(opk::generated::kChordStudioRomplerParams.size() == kNumParams,
                  "params.json and the Param enum are out of sync");
    opk::generated::registerChordStudioRomplerParams(params_);
    opk::generated::registerChordStudioRomplerMeters(meters_);
    meterL_ = meters_.find("out.l");
    meterR_ = meters_.find("out.r");

    for (int i = 0; i < kNumParams; ++i) {
        targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                   std::memory_order_relaxed);
    }

    romp::warmUpChordTables();

    static std::atomic<int> instanceCounter{0};
    instanceId_ = "rompler-" + std::to_string(instanceCounter.fetch_add(1));

    applyChordControls();
    lastGenMode_ = intValue(kGenMode);
}

ChordStudioRomplerPlugin::~ChordStudioRomplerPlugin() {
    romp::BandCoordinator::getInstance().unregister(instanceId_);
}

// ---------------------------------------------------------------- lifecycle

void ChordStudioRomplerPlugin::prepare(const PrepareContext& context) {
    sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
    maxBlockSize_ = std::max(1, context.maxBlockSize);

    synth_.prepare(sampleRate_, maxBlockSize_, 2);

    limiter_.prepare(sampleRate_);
    limiter_.setThreshold(-1.0f);
    limiter_.setRelease(50.0f);

    psu_.prepare(static_cast<float>(sampleRate_));
    psu_.reset();

    for (auto& stage : outputStage_) {
        stage.prepare(static_cast<float>(sampleRate_), 8.0f, 18000.0f);
        stage.setNoise(-104.0f, -112.0f);
    }
    // Decorrelate the two noise generators; a shared seed is mono hiss.
    outputStage_[1].noise.seed(0x51ED2701u);

    prepared_.store(true, std::memory_order_release);
    reset();
}

void ChordStudioRomplerPlugin::reset() {
    synth_.reset();
    limiter_.reset();
    psu_.reset();
    for (auto& stage : outputStage_) stage.reset();
    dcX_.fill(0.0f);
    dcY_.fill(0.0f);
    bandSyncCounter_ = 0;

    for (int i = 0; i < meters_.size(); ++i) meters_.setValue(i, meters_.info(i).min);
    scope_.clear();
}

int ChordStudioRomplerPlugin::latencySamples() const {
    if (!prepared_.load(std::memory_order_acquire)) return 0;
    const bool useStretch = intValue(kPitchMode) == static_cast<int>(romp::PitchMode::timePreserve) &&
                            intValue(kSustainMode) != static_cast<int>(romp::SustainMode::granular);
    return useStretch ? synth_.getVoice(0).getStretchLatencySamples() : 0;
}

// ------------------------------------------------------------------ process

void ChordStudioRomplerPlugin::process(const ProcessContext& context, const AudioBlock& audio,
                                       std::span<const Event> events) noexcept {
    const rt::ScopedNoDenormals noDenormals;
    if (!audio.valid()) return;

    const int numFrames = audio.numFrames;

    // 1. Automation events: normalised -> plain units.
    for (const Event& event : events) {
        if (event.type == EventType::ParamValue && event.param >= 0 && event.param < kNumParams &&
            std::isfinite(event.value)) {
            targets_[static_cast<std::size_t>(event.param)].store(
                params_.info(event.param).denormalise(event.value), std::memory_order_relaxed);
            if ((event.param >= kChordEnabled && event.param <= kChordTimingHumanize) ||
                event.param >= kChordStepBase) {
                chordDirty_.store(true, std::memory_order_release);
            } else if (event.param >= kBandSlot && event.param <= kBandLeader) {
                bandDirty_.store(true, std::memory_order_release);
            }
        }
    }

    // 2. Chord controls: one try_lock, never a blocking lock.
    if (chordDirty_.exchange(false, std::memory_order_acquire)) {
        romp::ChordControls controls = buildChordControls();
        if (!chordProgression_.applyControls(controls)) {
            chordDirty_.store(true, std::memory_order_release);
        }
    }

    // 3. Clear the output (the adapter may pass uninitialised buffers).
    for (int ch = 0; ch < audio.numChannels; ++ch) {
        if (audio.channels[ch] != nullptr) {
            std::fill_n(audio.channels[ch], numFrames, 0.0f);
        }
    }

    // 4. Publish the current sample/pool and push the parameter snapshot.
    const romp::SampleSource* rawSource = liveSource_.load(std::memory_order_acquire);
    const romp::SamplePoolView* rawPool = livePool_.load(std::memory_order_acquire);
    for (int i = 0; i < synth_.getNumVoices(); ++i) {
        auto& voice = synth_.getVoice(i);
        voice.setSource(rawSource);
        voice.setPool(rawPool);
    }
    pushParamsToVoices();

    // 5. Band relay: followers pick up the leader's progression (lock-free).
    bandSyncCounter_ += numFrames;
    if (bandSyncCounter_ >= 4096) {
        bandSyncCounter_ = 0;
        std::unique_lock<std::mutex> bandLock(bandSettingsLock_, std::try_to_lock);
        if (bandLock.owns_lock() && bandFollow_ && !bandLeader_) {
            romp::ChordSnapshot leader;
            if (romp::BandCoordinator::getInstance().readLeaderProgression(bandId_.c_str(), leader)) {
                chordProgression_.trySetSnapshot(leader);
            }
        }
    }

    // 6. Chord engine: input remap, sequencer and UI triggers.
    opk::EventList input;
    for (const Event& event : events) {
        if (event.type == EventType::NoteOn || event.type == EventType::NoteOff ||
            event.type == EventType::Midi) {
            input.add(event);
        }
    }

    opk::EventList finalList;
    opk::EventList remapped;
    chordProgression_.processInputMidi(input, remapped, numFrames);
    chordProgression_.processSequencer(finalList, numFrames, context.sampleRate,
                                       context.transport);
    chordProgression_.processOneShot(finalList, numFrames);
    chordProgression_.drainTriggerEvents(finalList, numFrames);
    for (const Event& event : remapped.view()) finalList.add(event);
    finalList.sortBySampleOffset();

    // 7. Shared analog supply: tick per sample with the current voice demand,
    // then hand every voice the same rail offsets for this block.
    {
        float demand = 0.0f;
        for (int i = 0; i < synth_.getNumVoices(); ++i) {
            const auto& voice = synth_.getVoice(i);
            if (voice.isVoiceActive()) demand += voice.getActivityLevel() * 0.26f;
        }
        for (int i = 0; i < numFrames; ++i) psu_.tick(demand);
        for (int i = 0; i < synth_.getNumVoices(); ++i) synth_.getVoice(i).setPowerSupply(psu_);
    }

    // 8. Voices.
    synth_.renderNextBlock(audio, finalList.view(), 0, numFrames);

    // 9. Master: volume -> DC blocker -> limiter -> analog output stage.
    const float volume = value(kVolume);
    for (int ch = 0; ch < audio.numChannels; ++ch) {
        if (audio.channels[ch] == nullptr) continue;
        float* d = audio.channels[ch];
        for (int i = 0; i < numFrames; ++i) d[i] *= volume;
    }

    constexpr float dcR = 0.9995f;
    for (int ch = 0; ch < std::min(audio.numChannels, 2); ++ch) {
        float* d = audio.channels[ch];
        if (d == nullptr) continue;
        float x1 = dcX_[static_cast<std::size_t>(ch)];
        float y1 = dcY_[static_cast<std::size_t>(ch)];
        for (int i = 0; i < numFrames; ++i) {
            const float x = d[i];
            const float y = x - x1 + dcR * y1;
            x1 = x;
            y1 = y;
            d[i] = y;
        }
        dcX_[static_cast<std::size_t>(ch)] = x1;
        dcY_[static_cast<std::size_t>(ch)] = y1;
    }

    limiter_.process(audio.numChannels > 0 ? audio.channels[0] : nullptr,
                     audio.numChannels > 1 ? audio.channels[1] : nullptr, numFrames);

    const float fs = static_cast<float>(std::max(8000.0, sampleRate_));
    const float drive = std::clamp(0.12f * volume, 0.0f, 1.0f);
    for (int ch = 0; ch < std::min(audio.numChannels, 2); ++ch) {
        float* d = audio.channels[ch];
        if (d == nullptr) continue;
        auto& stage = outputStage_[static_cast<std::size_t>(ch)];
        for (int i = 0; i < numFrames; ++i) d[i] = stage.process(d[i], drive, fs);
    }

    // 10. Meters and scope.
    float peakL = 0.0f;
    float peakR = 0.0f;
    const float* left = audio.numChannels > 0 ? audio.channels[0] : nullptr;
    const float* right = audio.numChannels > 1 ? audio.channels[1] : left;
    for (int i = 0; i < numFrames; ++i) {
        const float l = left != nullptr ? left[i] : 0.0f;
        const float r = right != nullptr ? right[i] : l;
        peakL = std::max(peakL, std::fabs(l));
        peakR = std::max(peakR, std::fabs(r));
        scope_.write(l, r);
    }
    meters_.setValue(meterL_, 20.0f * std::log10(std::max(peakL, 1.0e-6f)));
    meters_.setValue(meterR_, 20.0f * std::log10(std::max(peakR, 1.0e-6f)));
}

// ------------------------------------------------------------------- params

void ChordStudioRomplerPlugin::paramChanged(ParamIndex index, float plainValue) noexcept {
    if (index < 0 || index >= kNumParams || !std::isfinite(plainValue)) return;
    targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(plainValue),
                                                   std::memory_order_relaxed);

    if ((index >= kChordEnabled && index <= kChordTimingHumanize) || index >= kChordStepBase) {
        chordDirty_.store(true, std::memory_order_release);
    } else if (index >= kBandSlot && index <= kBandLeader) {
        bandDirty_.store(true, std::memory_order_release);
    }
}

float ChordStudioRomplerPlugin::paramValue(ParamIndex index) const noexcept {
    if (index < 0 || index >= kNumParams) return 0.0f;
    return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
}

// -------------------------------------------------------------------- state

void ChordStudioRomplerPlugin::saveState(StateWriter& writer) const {
    writer.writeU32(kStateMagic);
    writer.writeU32(kStateVersion);
    writer.writeU32(static_cast<std::uint32_t>(kNumParams));
    for (int i = 0; i < kNumParams; ++i) {
        writer.writeU64(params_.stableId(i));
        writer.writeF32(targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed));
    }

    chordProgression_.writeState(writer);

    writer.writeString(currentFolder_.string());
    writer.writeString(loadedSamplePath_);
    writer.writeU32(static_cast<std::uint32_t>(std::max(0, browserIndex_)));
    writer.writeU32(static_cast<std::uint32_t>(std::max(0, currentProgram_)));
}

bool ChordStudioRomplerPlugin::loadState(StateReader& reader) {
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint32_t count = 0;
    if (!reader.readU32(magic) || magic != kStateMagic) return false;
    if (!reader.readU32(version) || version == 0 || version > kStateVersion) return false;
    if (!reader.readU32(count) || count > static_cast<std::uint32_t>(opk::kMaxParams)) return false;

    for (std::uint32_t n = 0; n < count; ++n) {
        std::uint64_t id = 0;
        float value = 0.0f;
        if (!reader.readU64(id) || !reader.readF32(value)) return false;
        const ParamIndex index = params_.find(id);
        if (index != kInvalidParam && std::isfinite(value)) {
            targets_[static_cast<std::size_t>(index)].store(params_.info(index).clamp(value),
                                                           std::memory_order_relaxed);
        }
    }

    if (!chordProgression_.readState(reader)) return false;

    std::string_view folder;
    std::string_view samplePath;
    std::uint32_t browserIndex = 0;
    std::uint32_t program = 0;
    if (!reader.readString(folder) || !reader.readString(samplePath) ||
        !reader.readU32(browserIndex) || !reader.readU32(program)) {
        return false;
    }

    chordDirty_.store(true, std::memory_order_release);
    applyChordControls();

    bandDirty_.store(true, std::memory_order_release);
    applyBandSettings();

    currentProgram_ = static_cast<int>(program);
    browserIndex_ = static_cast<int>(browserIndex);

    std::error_code ec;
    if (!folder.empty() && std::filesystem::is_directory(folder, ec)) {
        refreshFolder(std::filesystem::path(std::string(folder)));
        selectBrowserSample(browserIndex_);
    } else if (!samplePath.empty() && std::filesystem::is_regular_file(samplePath, ec)) {
        loadSampleFile(std::string(samplePath));
    }
    return true;
}

// ----------------------------------------------------------------- programs

int ChordStudioRomplerPlugin::numPrograms() const {
    return static_cast<int>(factoryPresets().size());
}

const char* ChordStudioRomplerPlugin::programName(int index) const {
    const auto& presets = factoryPresets();
    if (index < 0 || index >= static_cast<int>(presets.size())) return nullptr;
    return presets[static_cast<std::size_t>(index)].name;
}

void ChordStudioRomplerPlugin::setProgram(int index) {
    const auto& presets = factoryPresets();
    if (index < 0 || index >= static_cast<int>(presets.size())) return;

    currentProgram_ = index;
    for (int i = 0; i < kNumParams; ++i) {
        targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                   std::memory_order_relaxed);
    }
    for (const auto& kv : presets[static_cast<std::size_t>(index)].params) {
        const ParamIndex found = params_.find(kv.first);
        if (found != kInvalidParam && found < kNumParams) {
            targets_[static_cast<std::size_t>(found)].store(params_.info(found).clamp(kv.second),
                                                           std::memory_order_relaxed);
        }
    }

    chordDirty_.store(true, std::memory_order_release);
    applyChordControls();
    bandDirty_.store(true, std::memory_order_release);
    applyBandSettings();
}

// ------------------------------------------------------------------- engine

void ChordStudioRomplerPlugin::pushParamsToVoices() noexcept {
    const auto sustainMode = static_cast<romp::SustainMode>(intValue(kSustainMode));
    const auto pitchMode = static_cast<romp::PitchMode>(intValue(kPitchMode));

    const float adsrA = value(kAttack);
    const float adsrD = value(kDecay);
    const float adsrS = value(kSustain);
    const float adsrR = value(kRelease);

    const float fenvA = value(kFilterAttack);
    const float fenvD = value(kFilterDecay);
    const float fenvS = value(kFilterSustain);
    const float fenvR = value(kFilterRelease);

    const double loopStart = static_cast<double>(value(kLoopStart));
    const double loopEnd = static_cast<double>(value(kLoopEnd));
    const double crossfade = static_cast<double>(value(kCrossfade));
    const int crossfadeCurve = intValue(kCrossfadeCurve);

    romp::GrainCloudParams grain;
    grain.grainSizeMs = static_cast<double>(value(kGrainSize));
    grain.density = static_cast<double>(value(kDensity));
    grain.spray = static_cast<double>(value(kSpray));
    grain.spread = static_cast<double>(value(kSpread));
    grain.drift = static_cast<double>(value(kGrainDrift));
    grain.window = intValue(kGrainWindow);
    grain.timePreserve = pitchMode == romp::PitchMode::timePreserve;

    const bool loopEnabled = value(kLoopEnabled) > 0.5f;
    const auto genMode = static_cast<romp::GenMode>(intValue(kGenMode));
    const float genProbability = value(kGenProbability);

    romp::FilterSettings filter;
    filter.type = static_cast<romp::FilterType>(intValue(kFilterType));
    filter.cutoffHz = static_cast<double>(value(kFilterCutoff));
    filter.resonance = static_cast<double>(value(kFilterReso));
    filter.drive = static_cast<double>(value(kFilterDrive));
    filter.envAmountOct = static_cast<double>(value(kFilterEnvAmount)) * 4.0;
    filter.keyTrack = static_cast<double>(value(kFilterKeyTrack));

    const romp::LfoSettings lfo1{static_cast<double>(value(kLfo1Rate)), intValue(kLfo1Shape),
                                 value(kLfo1Depth)};
    const romp::LfoSettings lfo2{static_cast<double>(value(kLfo2Rate)), intValue(kLfo2Shape),
                                 value(kLfo2Depth)};

    romp::ModMatrix mods;
    for (int i = 0; i < romp::kNumModSlots; ++i) {
        const int base = static_cast<int>(kMod1Source) + i * 3;
        mods[static_cast<std::size_t>(i)].source =
            static_cast<romp::ModSource>(static_cast<int>(value(static_cast<Param>(base))));
        mods[static_cast<std::size_t>(i)].dest =
            static_cast<romp::ModDest>(static_cast<int>(value(static_cast<Param>(base + 1))));
        mods[static_cast<std::size_t>(i)].amount = value(static_cast<Param>(base + 2));
    }

    const float modWheel = static_cast<float>(synth_.getCachedController(1, 1)) / 127.0f;
    const float drift = std::clamp(value(kGrainDrift), 0.0f, 1.0f);
    const float componentSpread = 0.30f + 0.70f * drift;

    for (int i = 0; i < synth_.getNumVoices(); ++i) {
        auto& v = synth_.getVoice(i);
        v.setComponentSpread(componentSpread);
        v.setAdsrParameters(adsrA, adsrD, adsrS, adsrR);
        v.setFilterEnvParameters(fenvA, fenvD, fenvS, fenvR);
        v.setSustainMode(sustainMode);
        v.setPitchMode(pitchMode);
        v.setLoopEnabled(loopEnabled);
        v.setLoopPoints(loopStart, loopEnd);
        v.setCrossfade(crossfade);
        v.setCrossfadeCurve(crossfadeCurve);
        v.setGranularParams(grain);
        v.setGenerativeMode(genMode, genProbability);
        v.setFilterSettings(filter);
        v.setLfoSettings(0, lfo1);
        v.setLfoSettings(1, lfo2);
        v.setModMatrix(mods);
        v.setModWheel(modWheel);
    }
}

romp::ChordControls ChordStudioRomplerPlugin::buildChordControls() const noexcept {
    romp::ChordControls controls;
    controls.enabled = value(kChordEnabled) > 0.5f;
    controls.mode = intValue(kChordMode);
    controls.inputMode = intValue(kChordInputMode);
    controls.length = intValue(kChordLength);
    controls.rateIndex = intValue(kChordRate);
    controls.latch = value(kChordLatch) > 0.5f;
    controls.keyRoot = intValue(kChordKeyRoot);
    controls.keyScale = intValue(kChordKeyScale);
    controls.styleIndex = intValue(kChordStyle);
    controls.genSeed = intValue(kChordSeed);
    controls.remapVelocity = intValue(kChordRemapVelocity);
    controls.gate = value(kChordGate);
    controls.strumMs = intValue(kChordStrumMs);
    controls.humanize = value(kChordHumanize);
    controls.playMode = intValue(kChordPlayMode);
    controls.bassSplit = value(kChordBassSplit) > 0.5f;
    controls.swing = value(kChordSwing);
    controls.velCurve = intValue(kChordVelCurve);
    controls.timingHumanizeMs = intValue(kChordTimingHumanize);

    for (int s = 0; s < romp::kChordSteps; ++s) {
        const int base = kChordStepBase + s * kStepFields;
        auto& step = controls.steps[static_cast<std::size_t>(s)];
        step.root = static_cast<int>(value(static_cast<Param>(base + kStepRoot)));
        step.quality = static_cast<int>(value(static_cast<Param>(base + kStepQuality)));
        step.octave = static_cast<int>(value(static_cast<Param>(base + kStepOctave)));
        step.inversion = static_cast<int>(value(static_cast<Param>(base + kStepInversion)));
        step.enabled = value(static_cast<Param>(base + kStepEnabled)) > 0.5f;
    }
    return controls;
}

void ChordStudioRomplerPlugin::applyChordControls() {
    if (chordProgression_.applyControls(buildChordControls())) {
        chordDirty_.store(false, std::memory_order_release);
    } else {
        chordDirty_.store(true, std::memory_order_release);
    }
}

void ChordStudioRomplerPlugin::writeBackChordSteps(const romp::ChordSnapshot& snap) {
    for (int s = 0; s < romp::kChordSteps; ++s) {
        const int base = kChordStepBase + s * kStepFields;
        const auto& step = snap.steps[static_cast<std::size_t>(s)];
        targets_[static_cast<std::size_t>(base + kStepRoot)].store(static_cast<float>(step.root));
        targets_[static_cast<std::size_t>(base + kStepQuality)].store(static_cast<float>(step.quality));
        targets_[static_cast<std::size_t>(base + kStepOctave)].store(static_cast<float>(step.octave));
        targets_[static_cast<std::size_t>(base + kStepInversion)].store(static_cast<float>(step.inversion));
        targets_[static_cast<std::size_t>(base + kStepEnabled)].store(step.enabled ? 1.0f : 0.0f);
    }
}

// ------------------------------------------------------------ sample loading

romp::SampleSourcePtr ChordStudioRomplerPlugin::decodeFile(const std::string& path,
                                                           std::string& error) {
    romp::LoadedAudio loaded = romp::loadAudioFile(path);
    if (!loaded.ok()) {
        error = "Unsupported or unreadable file: " + fileNameOf(path);
        return {};
    }

    auto source = std::make_shared<romp::SampleSource>();
    source->sampleRate = loaded.sampleRate;
    source->name = stemOf(path);
    source->sourcePath = path;

    // Root order: explicit filename note (piano_C4.wav, piano_060.wav), then
    // pitch analysis, then C4 as the last resort.
    bool explicitRoot = false;
    int root = romp::rootNoteFromFileName(source->name, 60, &explicitRoot);
    if (!explicitRoot) {
        const int detected = romp::detectRootNote(loaded.buffer, source->sampleRate);
        if (detected >= 0) root = detected;
    }
    source->rootNote = root;
    source->rootExplicit = explicitRoot;
    source->buffer = std::move(loaded.buffer);
    romp::buildMipmaps(*source);
    return source;
}

void ChordStudioRomplerPlugin::publishSource(const romp::SampleSourcePtr& newSource) {
    if (heldSource_ != nullptr) retiredSources_.push_back({heldSource_, nowMs()});
    heldSource_ = newSource;
    liveSource_.store(newSource.get(), std::memory_order_release);
}

void ChordStudioRomplerPlugin::computePeaks(const romp::SampleSource& source) {
    peakMin_.assign(kPeakBuckets, 0.0f);
    peakMax_.assign(kPeakBuckets, 0.0f);

    const int n = source.numSamples();
    const int channels = source.numChannels();
    if (n <= 0 || channels <= 0) return;

    for (int b = 0; b < kPeakBuckets; ++b) {
        const int start = static_cast<int>(static_cast<std::int64_t>(b) * n / kPeakBuckets);
        const int end = std::max(start + 1, static_cast<int>(static_cast<std::int64_t>(b + 1) * n / kPeakBuckets));

        float lo = 1.0e9f, hi = -1.0e9f;
        for (int ch = 0; ch < channels; ++ch) {
            for (int i = start; i < end && i < n; ++i) {
                const float v = source.buffer.getSample(ch, i);
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
        }
        if (lo > hi) {
            lo = 0.0f;
            hi = 0.0f;
        }
        peakMin_[static_cast<std::size_t>(b)] = lo;
        peakMax_[static_cast<std::size_t>(b)] = hi;
    }
}

void ChordStudioRomplerPlugin::loadSampleFile(const std::string& path) {
    std::string error;
    auto source = decodeFile(path, error);
    if (source == nullptr) {
        lastError_ = error;
        return;
    }

    computePeaks(*source);
    publishSource(source);

    loadedSampleName_ = source->name;
    loadedSamplePath_ = path;
    lastError_.clear();

    const auto it = std::find(folderFiles_.begin(), folderFiles_.end(), path);
    if (it != folderFiles_.end()) browserIndex_ = static_cast<int>(it - folderFiles_.begin());
}

void ChordStudioRomplerPlugin::refreshFolder(const std::filesystem::path& folder) {
    currentFolder_ = folder;
    folderFiles_.clear();

    std::error_code ec;
    if (std::filesystem::is_directory(folder, ec)) {
        for (std::filesystem::recursive_directory_iterator
                 it(folder, std::filesystem::directory_options::skip_permission_denied, ec),
             end;
             !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file()) continue;
            if (!romp::packs::isAudioFile(it->path())) continue;
            // Impulses are reverb IRs, not playable notes.
            if (romp::packs::isImpulseResponseFolder(it->path().parent_path())) continue;
            folderFiles_.push_back(it->path().string());
            if (static_cast<int>(folderFiles_.size()) >= kMaxScanFiles) break;
        }
    }

    std::sort(folderFiles_.begin(), folderFiles_.end(),
              [](const std::string& a, const std::string& b) {
                  return toLower(a) < toLower(b);
              });

    browserIndex_ = 0;

    if (folderFiles_.empty()) {
        lastError_ = std::filesystem::is_directory(folder, ec) ? "No audio files in this folder"
                                                              : "Folder not found";
        return;
    }

    loadSampleFile(folderFiles_[0]);
    updatePlayMode();

    if (intValue(kGenMode) != 0) {
        buildPool();
    } else {
        buildAutoMap();
    }

    lastGenMode_ = intValue(kGenMode);
}

void ChordStudioRomplerPlugin::loadFolder(const std::filesystem::path& folder) {
    refreshFolder(folder);
}

void ChordStudioRomplerPlugin::updatePlayMode() {
    // Category folders decide the articulation: bass and lead are mono and cut
    // off, everything else stacks.
    const std::string path = currentFolder_.string();
    const bool mono = containsIgnoreCase(path, "bass") || containsIgnoreCase(path, "lead");
    synth_.setMono(mono);
    synth_.setSoftLimit(mono ? 1 : 16);
}

void ChordStudioRomplerPlugin::buildAutoMap() {
    auto retirePool = [this] {
        if (heldPool_ != nullptr) {
            retiredPools_.push_back({heldPool_, nowMs()});
            heldPool_.reset();
        }
        livePool_.store(nullptr, std::memory_order_release);
    };

    const int n = static_cast<int>(folderFiles_.size());
    if (n < 2 || n > 256) {
        retirePool();
        autoMapInfo_ = n > 256 ? "set too large to auto-map - open a subfolder" : std::string();
        return;
    }

    struct Candidate {
        int root = 60;
        int index = 0;
    };
    std::vector<Candidate> candidates;

    for (int i = 0; i < n; ++i) {
        bool explicitRoot = false;
        int r = romp::rootNoteFromFileName(stemOf(folderFiles_[static_cast<std::size_t>(i)]), -1,
                                           &explicitRoot);
        if (!explicitRoot) r = romp::detectRootNoteFromFile(folderFiles_[static_cast<std::size_t>(i)]);
        if (r >= 0) candidates.push_back({r, i});
    }

    if (candidates.size() < 2) {
        retirePool();
        autoMapInfo_ = "no pitched samples found";
        return;
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.root < b.root; });

    std::vector<Candidate> unique;
    for (const auto& c : candidates) {
        if (unique.empty() || unique.back().root != c.root) unique.push_back(c);
    }

    if (unique.size() < 2) {
        retirePool();
        autoMapInfo_ = "set has only one root";
        return;
    }

    // Keep the map bounded: 24 zones is enough for smooth chromatic playback
    // and keeps memory/analysis time predictable.
    constexpr int kZones = 24;
    std::vector<Candidate> chosen;
    if (static_cast<int>(unique.size()) <= kZones) {
        chosen = unique;
    } else {
        for (int j = 0; j < kZones; ++j) {
            const std::size_t idx = static_cast<std::size_t>(std::lround(
                static_cast<double>(j) * static_cast<double>(unique.size() - 1) / (kZones - 1)));
            chosen.push_back(unique[idx]);
        }
    }

    auto view = std::make_shared<romp::SamplePoolView>();
    for (const auto& c : chosen) {
        std::string error;
        if (auto s = decodeFile(folderFiles_[static_cast<std::size_t>(c.index)], error)) {
            view->sources.push_back(s);
            romp::KeyZone zone;
            zone.source = s;
            zone.root = s->rootNote;
            view->zones.push_back(zone);
        }
    }

    if (view->zones.size() < 2) {
        retirePool();
        autoMapInfo_ = "auto-map failed (no decoded zones)";
        return;
    }

    std::sort(view->zones.begin(), view->zones.end(),
              [](const romp::KeyZone& a, const romp::KeyZone& b) { return a.root < b.root; });

    for (std::size_t i = 0; i < view->zones.size(); ++i) {
        const int root = view->zones[i].root;
        const int prev = i == 0 ? root - 12 : view->zones[i - 1].root;
        const int next = i + 1 == view->zones.size() ? root + 12 : view->zones[i + 1].root;
        view->zones[i].low = i == 0 ? 0 : (prev + root + 1) / 2;
        view->zones[i].high = i + 1 == view->zones.size() ? 127 : (root + next) / 2;
    }

    view->autoMapped = true;
    retirePool();
    heldPool_ = view;
    livePool_.store(view.get(), std::memory_order_release);

    autoMapInfo_ = "auto-mapped " + std::to_string(view->zones.size()) + " zones from " +
                   std::to_string(candidates.size()) + " pitched files";
}

void ChordStudioRomplerPlugin::buildPool() {
    auto view = std::make_shared<romp::SamplePoolView>();
    const int count = std::min(kGenPoolSize, static_cast<int>(folderFiles_.size()));

    for (int i = 0; i < count; ++i) {
        std::string error;
        if (auto source = decodeFile(folderFiles_[static_cast<std::size_t>(i)], error)) {
            view->sources.push_back(source);
        }
    }

    if (heldPool_ != nullptr) retiredPools_.push_back({heldPool_, nowMs()});
    heldPool_ = view;
    livePool_.store(view.get(), std::memory_order_release);
}

void ChordStudioRomplerPlugin::selectBrowserSample(int index) {
    if (folderFiles_.empty()) return;
    browserIndex_ = std::clamp(index, 0, static_cast<int>(folderFiles_.size()) - 1);
    loadSampleFile(folderFiles_[static_cast<std::size_t>(browserIndex_)]);
}

void ChordStudioRomplerPlugin::stepBrowserSample(int delta) {
    if (folderFiles_.empty()) return;
    const int count = static_cast<int>(folderFiles_.size());
    selectBrowserSample((browserIndex_ + (delta % count) + count) % count);
}

void ChordStudioRomplerPlugin::pruneRetired() {
    const double now = nowMs();

    auto sweep = [now](auto& pool) {
        for (auto it = pool.begin(); it != pool.end();) {
            // Only free once the grace period has passed and no voice holds a
            // reference (use_count()==1 means the pin is the sole owner).
            if (now - it->retiredAt > kReclaimGraceMs && it->ptr.use_count() == 1) {
                it = pool.erase(it);
            } else {
                ++it;
            }
        }
    };
    sweep(retiredSources_);
    sweep(retiredPools_);
}

// -------------------------------------------------------------------- packs

std::filesystem::path ChordStudioRomplerPlugin::packsRootFolder() {
    return appDataDir() / "Packs";
}

std::filesystem::path ChordStudioRomplerPlugin::packsRegistryFile() {
    return appDataDir() / "packs.json";
}

void ChordStudioRomplerPlugin::ensurePacksScanned() {
    if (!packsScanned_) scanPacks();
}

void ChordStudioRomplerPlugin::scanPacks() {
    packsScanned_ = true;

    // Materialise the drop-in location so a user can simply copy packs in.
    const auto dropIn = packsRootFolder();
    std::error_code ec;
    if (!std::filesystem::is_directory(dropIn, ec)) std::filesystem::create_directories(dropIn, ec);

    romp::packs::ScanConfig config;
    config.registryFile = packsRegistryFile();
    config.dropInFolder = dropIn;
    config.maxSoundsPerPack = kMaxPackSounds;
    config.maxPacks = kMaxPacks;
    packList_ = romp::packs::scan(config);
}

void ChordStudioRomplerPlugin::rescanPacks() {
    packsScanned_ = false;
    ensurePacksScanned();
}

const std::vector<romp::packs::PackInfo>& ChordStudioRomplerPlugin::getPacks() {
    ensurePacksScanned();
    return packList_;
}

bool ChordStudioRomplerPlugin::loadPack(const std::string& path) {
    const std::filesystem::path dir(path);
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
        lastError_ = "Pack folder not found: " + path;
        return false;
    }
    loadFolder(dir);
    return !folderFiles_.empty();
}

void ChordStudioRomplerPlugin::addPackRoot(const std::filesystem::path& folder) {
    std::error_code ec;
    if (!std::filesystem::is_directory(folder, ec)) return;

    // Raw entries, not readRoots(): a root on an unplugged drive must stay in
    // the registry instead of being silently pruned by this write.
    auto roots = romp::packs::readRootEntries(packsRegistryFile());

    const bool alreadyCovered =
        std::any_of(roots.begin(), roots.end(), [&](const std::filesystem::path& r) {
            return toLower(r.string()) == toLower(folder.string()) || isChildOfPath(folder, r);
        });

    if (!alreadyCovered) {
        // Registering a parent makes nested roots redundant.
        roots.erase(std::remove_if(roots.begin(), roots.end(),
                                   [&](const std::filesystem::path& r) { return isChildOfPath(r, folder); }),
                    roots.end());
        roots.push_back(folder);
        romp::packs::writeRoots(packsRegistryFile(), roots);
    }

    rescanPacks();
}

// --------------------------------------------------------------- UI bridge

std::string ChordStudioRomplerPlugin::uiStateJson() {
    pruneRetired();

    // Rebuild the generative pool when the mode changed since the last poll
    // (the original did this from a 1 Hz timer; OPK has no timer thread).
    const int genMode = intValue(kGenMode);
    if (genMode != lastGenMode_) {
        lastGenMode_ = genMode;
        if (genMode != 0) {
            buildPool();
        } else if (!folderFiles_.empty()) {
            buildAutoMap();
        }
    }

    applyBandSettings();
    publishBandState();

    std::string out;
    out.reserve(8192);
    out += "{\"sample\":\"";
    appendEscaped(out, loadedSampleName_.empty() ? "-" : loadedSampleName_);
    out += "\",\"samplePath\":\"";
    appendEscaped(out, loadedSamplePath_);
    out += "\",\"folder\":\"";
    appendEscaped(out, currentFolder_.string());
    out += "\",";
    out += "\"browserIndex\":" + std::to_string(browserIndex_);
    out += ",\"numSamples\":" + std::to_string(folderFiles_.size());
    out += ",\"error\":\"";
    appendEscaped(out, lastError_);
    out += "\",\"autoMapInfo\":\"";
    appendEscaped(out, autoMapInfo_);
    out += "\",\"mono\":";
    out += synth_.isMono() ? "true" : "false";
    out += ",\"sustainMode\":" + std::to_string(intValue(kSustainMode));
    out += ",\"pitchMode\":" + std::to_string(intValue(kPitchMode));
    out += ",\"genMode\":" + std::to_string(intValue(kGenMode));
    out += ",\"activeVoices\":" + std::to_string(synth_.getActiveVoiceCount());
    out += ",\"voiceCount\":" + std::to_string(synth_.getNumVoices());
    out += ",\"peaksMin\":[";
    for (std::size_t i = 0; i < peakMin_.size(); ++i) {
        if (i != 0) out += ',';
        appendFloat(out, peakMin_[i]);
    }
    out += "],\"peaksMax\":[";
    for (std::size_t i = 0; i < peakMax_.size(); ++i) {
        if (i != 0) out += ',';
        appendFloat(out, peakMax_[i]);
    }
    out += "],\"packs\":[";
    ensurePacksScanned();
    for (std::size_t i = 0; i < packList_.size(); ++i) {
        if (i != 0) out += ',';
        const auto& pack = packList_[i];
        out += "{\"name\":\"";
        appendEscaped(out, pack.name);
        out += "\",\"group\":\"";
        appendEscaped(out, pack.group);
        out += "\",\"category\":\"";
        appendEscaped(out, pack.category);
        out += "\",\"path\":\"";
        appendEscaped(out, pack.path);
        out += "\",\"numSounds\":" + std::to_string(pack.numSounds);
        out += ",\"isRoot\":";
        out += pack.isRoot ? "true" : "false";
        out += ",\"depth\":" + std::to_string(pack.depth);
        out += '}';
    }
    out += "],\"chord\":";
    out += chordProgression_.toJson();
    out += ",\"band\":";
    out += bandStateJson();
    out += '}';
    return out;
}

std::string ChordStudioRomplerPlugin::bandStateJson() const {
    const auto snap = romp::BandCoordinator::getInstance().getSnapshot(bandId_, instanceId_);

    std::string out;
    out += "{\"bandId\":\"";
    appendEscaped(out, bandId_);
    out += "\",\"role\":\"";
    appendEscaped(out, bandRole_);
    out += "\",\"instrument\":\"";
    appendEscaped(out, bandInstrument_);
    out += "\",\"isLeader\":";
    out += bandLeader_ ? "true" : "false";
    out += ",\"followBand\":";
    out += bandFollow_ ? "true" : "false";
    out += ",\"instanceId\":\"";
    appendEscaped(out, instanceId_);
    out += "\",\"hasLeader\":";
    out += snap.hasLeader ? "true" : "false";
    out += ",\"leaderId\":\"";
    appendEscaped(out, snap.leader.instanceId);
    out += "\",\"leaderRole\":\"";
    appendEscaped(out, snap.leader.role);
    out += "\",\"leaderInstrument\":\"";
    appendEscaped(out, snap.leader.instrument);
    out += "\",\"leaderDetected\":\"";
    appendEscaped(out, snap.leader.detectedSymbol);
    out += "\",\"members\":[";
    for (std::size_t i = 0; i < snap.members.size(); ++i) {
        if (i != 0) out += ',';
        const auto& m = snap.members[i];
        out += "{\"instanceId\":\"";
        appendEscaped(out, m.instanceId);
        out += "\",\"role\":\"";
        appendEscaped(out, m.role);
        out += "\",\"instrument\":\"";
        appendEscaped(out, m.instrument);
        out += "\",\"isLeader\":";
        out += m.isLeader ? "true" : "false";
        out += ",\"followBand\":";
        out += m.followBand ? "true" : "false";
        out += ",\"detectedSymbol\":\"";
        appendEscaped(out, m.detectedSymbol);
        out += "\",\"currentStep\":" + std::to_string(m.currentStep);
        out += ",\"isSelf\":";
        out += m.instanceId == instanceId_ ? "true" : "false";
        out += '}';
    }
    out += "]}";
    return out;
}

void ChordStudioRomplerPlugin::applyBandSettings() {
    const int slot = std::clamp(intValue(kBandSlot), 0, 15);
    const std::string bandId = slot == 0 ? "Default" : "Band " + std::to_string(slot);
    const int role = std::clamp(intValue(kBandRole), 0, 7);
    const std::string roleName = kBandRoles[role];
    const bool follow = value(kBandFollow) > 0.5f;
    const bool leader = value(kBandLeader) > 0.5f;

    bool becameLeader = false;
    {
        // The audio thread reads these fields under a try_lock for leader sync.
        const std::lock_guard<std::mutex> guard(bandSettingsLock_);
        bandId_ = bandId;
        bandRole_ = roleName;
        bandFollow_ = follow;
        if (leader && !bandLeader_) {
            bandLeader_ = true;
            becameLeader = true;
        } else if (!leader) {
            bandLeader_ = false;
        }
    }

    if (becameLeader) romp::BandCoordinator::getInstance().setLeader(bandId_, instanceId_);
    bandDirty_.store(false, std::memory_order_release);
}

void ChordStudioRomplerPlugin::publishBandState() {
    romp::BandMemberState member;
    member.instanceId = instanceId_;
    member.bandId = bandId_;
    member.role = bandRole_;
    member.instrument = bandInstrument_;
    member.isLeader = bandLeader_;
    member.followBand = bandFollow_;
    member.lastSeenMs = nowMs();

    const auto snap = chordProgression_.getSnapshot();
    member.hasChord = true;
    member.keyRoot = snap.keyRoot;
    member.keyScale = snap.keyScale;
    member.styleIndex = snap.styleIndex;
    member.currentStep = snap.currentStep;
    member.length = snap.length;
    member.detectedSymbol = chordProgression_.getDetectedChord().symbol;
    member.progression = snap;

    auto& coordinator = romp::BandCoordinator::getInstance();
    coordinator.registerOrUpdate(member);
    if (bandLeader_) coordinator.setLeader(bandId_, instanceId_);
}

std::string ChordStudioRomplerPlugin::uiAction(std::string_view actionId,
                                               std::string_view payload) {
    const std::string action(actionId);
    const std::string data(payload);

    if (action == "loadsample" && !data.empty()) {
        loadSampleFile(data);
    } else if (action == "loadbank" && !data.empty()) {
        loadFolder(std::filesystem::path(data).parent_path());
    } else if (action == "addpackroot" && !data.empty()) {
        addPackRoot(std::filesystem::path(data).parent_path());
    } else if (action == "packs.rescan") {
        rescanPacks();
    } else if (action == "sample.prev") {
        stepBrowserSample(-1);
    } else if (action == "sample.next") {
        stepBrowserSample(1);
    } else if (action == "chord.generate" || action == "chord.reroll" ||
               action == "chord.randomize") {
        applyChordControls();
        if (action == "chord.reroll") {
            const int seed = (intValue(kChordSeed) + 1) % 10000;
            targets_[static_cast<std::size_t>(kChordSeed)].store(static_cast<float>(seed));
        }
        if (action == "chord.randomize") {
            // Deterministic variation: advance the seed parameter instead of
            // a clock-seeded random, so the same state always renders the same.
            const int seed = (intValue(kChordSeed) + 1) % 10000;
            targets_[static_cast<std::size_t>(kChordSeed)].store(static_cast<float>(seed));
            chordProgression_.randomizeProgression(0.55f, true, seed);
        } else {
            chordProgression_.generateProgression(intValue(kChordStyle), intValue(kChordKeyRoot),
                                                  intValue(kChordKeyScale), intValue(kChordSeed),
                                                  intValue(kChordLength));
        }
        writeBackChordSteps(chordProgression_.getSnapshot());
        applyChordControls();
    } else if (action.rfind("chord.trigger.", 0) == 0) {
        const int step = std::clamp(std::atoi(action.c_str() + 14), 1, romp::kChordSteps);
        static constexpr double kStepBeats[4] = {1.0, 0.5, 0.25, 0.125};
        const double beats = kStepBeats[std::clamp(intValue(kChordRate), 0, 3)];
        const double seconds = (60.0 / 120.0) * beats;
        const int duration = std::max(
            1, static_cast<int>(seconds * value(kChordGate) * static_cast<double>(sampleRate_)));
        chordProgression_.requestStepTrigger(step - 1, 0.85f, duration);
    } else if (action == "chord.release") {
        chordProgression_.requestReleaseOneShot();
    }

    return uiStateJson();
}

} // namespace opk::plugins
