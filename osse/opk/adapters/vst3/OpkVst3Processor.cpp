#include "OpkVst3Processor.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>

#include <nlohmann/json.hpp>

#include "OpkParameter.h"
#include "opk/profile.h"
#include "opk/response.h"
#include "opk/scope.h"
#include "opk/version.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#if defined(_WIN32)
#include "WebView2View.h"

#include <commdlg.h>
#include <shobjidl.h>
#endif

namespace opk::vst3 {
namespace {

// Adapter envelope inside the OPK state chunk:
//   u32 magic "OPKA" | u16 adapterVersion | u16 reserved | plugin payload...
constexpr std::uint32_t kAdapterMagic = 0x414B504FU;
// v2 appends the current program index after the header.
constexpr std::uint16_t kAdapterVersion = 2;
// User preset file: magic | version | reserved | plugin uniqueId | size | state
constexpr std::uint32_t kPresetMagic = 0x50504B4FU; // "OPKP"
constexpr std::uint16_t kPresetVersion = 1;
constexpr std::size_t kStateCapacity = 8u << 20;
constexpr std::size_t kMaxHostState = 16u << 20;

// Host-visible program selector (kIsProgramChange). Some hosts expose factory
// programs only through this parameter, so the IUnitInfo program list alone is
// not always enough.
class OpkProgramParameter final : public Steinberg::Vst::Parameter {
  public:
    OpkProgramParameter(const opk::Plugin& plugin, Steinberg::Vst::ParamID tag)
        : plugin_(plugin) {
        info.id = tag;
        info.flags = Steinberg::Vst::ParameterInfo::kIsProgramChange |
                     Steinberg::Vst::ParameterInfo::kIsList;
        info.unitId = Steinberg::Vst::kRootUnitId;
        info.stepCount = std::max(0, plugin.numPrograms() - 1);
        info.defaultNormalizedValue = 0.0;
        setPrecision(0);
        Steinberg::UString(info.title, USTRINGSIZE(info.title)).fromAscii("Program", 7);
        Steinberg::UString(info.shortTitle, USTRINGSIZE(info.shortTitle)).fromAscii("Program", 7);
        setNormalized(0.0);
    }

    void toString(Steinberg::Vst::ParamValue normalized,
                  Steinberg::Vst::String128 string) const override {
        const int count = plugin_.numPrograms();
        const int index =
            count > 1 ? std::clamp(static_cast<int>(std::lround(normalized * (count - 1))), 0,
                                  count - 1)
                      : 0;
        const char* name = count > 0 ? plugin_.programName(index) : nullptr;
        const std::string_view text = name != nullptr ? std::string_view(name) : std::string_view();
        std::fill_n(string, 128, Steinberg::Vst::TChar{0});
        Steinberg::UString(string, 128).fromAscii(text.data(),
                                                 static_cast<Steinberg::int32>(text.size()));
    }

  private:
    const opk::Plugin& plugin_;
};

#if defined(_WIN32)
std::string toUtf8(const wchar_t* text) {
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string result(static_cast<std::size_t>(size - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
    return result;
}

// Native open dialog for UI file actions. Empty result means cancelled.
// `initialDir` (UTF-8) seeds the dialog location when it names a directory.
std::string chooseFileDialog(const std::string& initialDir = {}) {
    std::vector<wchar_t> path(4096, L'\0');
    std::wstring initial;
    if (!initialDir.empty()) {
        const int size = ::MultiByteToWideChar(CP_UTF8, 0, initialDir.data(),
                                              static_cast<int>(initialDir.size()), nullptr, 0);
        if (size > 0) {
            std::wstring candidate(static_cast<std::size_t>(size), L'\0');
            ::MultiByteToWideChar(CP_UTF8, 0, initialDir.data(),
                                  static_cast<int>(initialDir.size()), candidate.data(), size);
            std::error_code ec;
            if (std::filesystem::is_directory(candidate, ec)) initial = std::move(candidate);
        }
    }
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter =
        L"Impulse responses (*.wav;*.aif;*.aiff)\0*.wav;*.aif;*.aiff\0"
        L"Audio files (*.wav;*.aif;*.aiff;*.flac;*.ogg)\0*.wav;*.aif;*.aiff;*.flac;*.ogg\0"
        L"All files (*.*)\0*.*\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrInitialDir = initial.empty() ? nullptr : initial.c_str();
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (::GetOpenFileNameW(&dialog) == FALSE) return {};
    return toUtf8(path.data());
}

// Native save dialog for preset export. Empty result means cancelled.
std::string chooseSaveFileDialog() {
    std::vector<wchar_t> path(4096, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter = L"OPK presets (*.opkpreset)\0*.opkpreset\0All files (*.*)\0*.*\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = L"opkpreset";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (::GetSaveFileNameW(&dialog) == FALSE) return {};
    return toUtf8(path.data());
}

// Native folder dialog for UI folder actions: a "file" action whose payload is
// "folder". Empty result means cancelled.
std::string chooseFolderDialog() {
    // The host normally owns COM on the UI thread; tolerate a different mode.
    const HRESULT comInit = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::string result;
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&dialog)))) {
        DWORD options = 0;
        if (SUCCEEDED(dialog->GetOptions(&options)) &&
            SUCCEEDED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                                        FOS_PATHMUSTEXIST))) {
            if (SUCCEEDED(dialog->Show(nullptr))) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(dialog->GetResult(&item))) {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                        result = toUtf8(path);
                        ::CoTaskMemFree(path);
                    }
                    item->Release();
                }
            }
        }
        dialog->Release();
    }
    if (SUCCEEDED(comInit)) ::CoUninitialize();
    return result;
}
#else
std::string chooseFileDialog(const std::string& = {}) { return {}; }
std::string chooseSaveFileDialog() { return {}; }
std::string chooseFolderDialog() { return {}; }
#endif

// Copy an ASCII bus name into the SDK's fixed TChar buffer.
void toBusName(std::string_view text, Steinberg::Vst::String128 out) {
    Steinberg::UString(out, 128)
        .fromAscii(text.data(), static_cast<Steinberg::int32>(text.size()));
}

} // namespace

OpkVst3Processor::OpkVst3Processor(std::unique_ptr<opk::Plugin> plugin) noexcept
    : plugin_(std::move(plugin)) {}

OpkVst3Processor::~OpkVst3Processor() noexcept = default;

//------------------------------------------------------------------------
Steinberg::tresult PLUGIN_API OpkVst3Processor::initialize(Steinberg::FUnknown* context) {
    const Steinberg::tresult result = SingleComponentEffect::initialize(context);
    if (result != Steinberg::kResultOk) return result;
    if (!plugin_) return Steinberg::kResultFalse;

    // initialize() may run again after terminate(): the SDK base removed all
    // busses and parameters, so only add them when they are absent.
    busCount_ = plugin_->numBuses();
    if (busCount_ > kMaxHostBuses) return Steinberg::kResultFalse;
    inputBusCount_ = 0;
    outputBusCount_ = 0;
    int mainInputs = 0;
    int mainOutputs = 0;
    for (int i = 0; i < busCount_; ++i) {
        const opk::BusInfo bus = plugin_->busInfo(i);
        if (bus.direction == opk::BusDirection::Input) {
            inputBusInfos_[static_cast<std::size_t>(inputBusCount_++)] = bus;
        } else {
            outputBusInfos_[static_cast<std::size_t>(outputBusCount_++)] = bus;
        }
        if (bus.kind == opk::BusKind::Main) {
            if (bus.direction == opk::BusDirection::Input) ++mainInputs;
            else ++mainOutputs;
        }
    }
    if (busCount_ > 0 && (mainOutputs != 1 || mainInputs > 1)) return Steinberg::kResultFalse;

    if (getBusCount(Steinberg::Vst::kAudio, Steinberg::Vst::kInput) == 0 &&
        getBusCount(Steinberg::Vst::kAudio, Steinberg::Vst::kOutput) == 0) {
        if (busCount_ == 0) {
            // Default: instruments have no audio input; effects do.
            if (!plugin_->info().isInstrument) {
                addAudioInput(STR16("Stereo In"), Steinberg::Vst::SpeakerArr::kStereo);
            }
            addAudioOutput(STR16("Stereo Out"), Steinberg::Vst::SpeakerArr::kStereo);
        } else {
            for (int i = 0; i < busCount_; ++i) {
                const opk::BusInfo bus = plugin_->busInfo(i);
                Steinberg::Vst::String128 name{};
                toBusName(bus.name, name);
                const Steinberg::Vst::SpeakerArrangement arrangement =
                    bus.maxChannels >= 2 ? Steinberg::Vst::SpeakerArr::kStereo
                                         : Steinberg::Vst::SpeakerArr::kMono;
                const Steinberg::Vst::BusTypes type =
                    bus.kind == opk::BusKind::Main ? Steinberg::Vst::kMain : Steinberg::Vst::kAux;
                Steinberg::uint32 flags = 0;
                if (!bus.optional) flags |= Steinberg::Vst::BusInfo::kDefaultActive;
                if (bus.direction == opk::BusDirection::Input) {
                    addAudioInput(name, arrangement, type, flags);
                } else {
                    addAudioOutput(name, arrangement, type, flags);
                }
            }
        }
    }
    if (getBusCount(Steinberg::Vst::kEvent, Steinberg::Vst::kInput) == 0) {
        addEventInput(STR16("Event In"), 16);
    }

    processContextRequirements.needTempo()
        .needProjectTimeMusic()
        .needTransportState()
        .needTimeSignature();

    if (bindingCount_ > 0) return Steinberg::kResultOk; // already registered

    const opk::ParamRegistry& registry = plugin_->params();
    for (int i = 0; i < registry.size(); ++i) {
        const opk::ParamInfo& meta = registry.info(i);
        const Steinberg::Vst::ParamID vstId = vst3ParamId(meta.id);

        // A 32-bit hash collision would silently misroute automation. Fail the
        // plugin load instead; a unit test catches it before release.
        for (int b = 0; b < bindingCount_; ++b) {
            if (bindings_[static_cast<std::size_t>(b)].vstId == vstId) {
                return Steinberg::kResultFalse;
            }
        }

        parameters.addParameter(new OpkParameter(meta, vstId));
        bindings_[static_cast<std::size_t>(bindingCount_)] = ParamBinding{vstId, i};
        tagsByIndex_[static_cast<std::size_t>(i)] = vstId;
        ++bindingCount_;
    }

    std::sort(bindings_.begin(), bindings_.begin() + bindingCount_,
              [](const ParamBinding& a, const ParamBinding& b) { return a.vstId < b.vstId; });

    // Host-visible program list (factory presets) backed by the plugin's
    // program API. IProgramListData serves the per-program state chunks.
    const int programCount = plugin_->numPrograms();
    if (programCount > 0 && getUnitCount() == 0) {
        Steinberg::Vst::UnitInfo unitInfo{};
        unitInfo.id = Steinberg::Vst::kRootUnitId;
        unitInfo.parentUnitId = Steinberg::Vst::kNoParentUnitId;
        unitInfo.programListId = kProgramListId;
        Steinberg::UString(unitInfo.name, 128).fromAscii("Root", 4);
        addUnit(new Steinberg::Vst::Unit(unitInfo));
    }
    if (programCount > 0 && getProgramListCount() == 0) {
        Steinberg::Vst::String128 listName{};
        Steinberg::UString(listName, 128).fromAscii("Programs", 8);
        auto* list = new Steinberg::Vst::ProgramList(listName, kProgramListId,
                                                    Steinberg::Vst::kRootUnitId);
        for (int i = 0; i < programCount; ++i) {
            const char* programName = plugin_->programName(i);
            const std::string_view text = programName != nullptr ? programName : "";
            Steinberg::Vst::String128 name{};
            Steinberg::UString(name, 128).fromAscii(text.data(), static_cast<Steinberg::int32>(text.size()));
            list->addProgram(name);
        }
        addProgramList(list);
    }

    // Host-visible program selector beside the IUnitInfo program list.
    if (programCount > 0 && parameters.getParameter(kProgramChangeTag) == nullptr) {
        parameters.addParameter(new OpkProgramParameter(*plugin_, kProgramChangeTag));
    }

    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API OpkVst3Processor::terminate() {
    // Keep the OPK instance: the host may initialize this component again
    // (the SDK validator does exactly that). It dies with the object.
    // The SDK base clears parameters and busses, so drop the bindings too.
    bindingCount_ = 0;
    return SingleComponentEffect::terminate();
}

//------------------------------------------------------------------------
Steinberg::tresult PLUGIN_API OpkVst3Processor::setActive(Steinberg::TBool state) {
    if (state && plugin_) plugin_->reset();
    return SingleComponentEffect::setActive(state);
}

Steinberg::tresult PLUGIN_API
OpkVst3Processor::setupProcessing(Steinberg::Vst::ProcessSetup& setup) {
    const Steinberg::tresult result = SingleComponentEffect::setupProcessing(setup);
    if (result == Steinberg::kResultOk && plugin_) {
        plugin_->prepare(
            opk::PrepareContext{setup.sampleRate, static_cast<int>(setup.maxSamplesPerBlock)});
        // Scratch for 64-bit host buffers: two channels per bus, one block each.
        maxBlockSize_ = static_cast<int>(setup.maxSamplesPerBlock);
        scratch_.assign(static_cast<std::size_t>(maxBlockSize_) * kMaxScratchChannels, 0.0f);
        for (int c = 0; c < kMaxScratchChannels; ++c) {
            scratchChannels_[c] = scratch_.data() + static_cast<std::size_t>(c) * maxBlockSize_;
        }
        silenceIn_.assign(static_cast<std::size_t>(maxBlockSize_) * kMaxScratchChannels, 0.0f);
        silenceOut_.assign(static_cast<std::size_t>(maxBlockSize_) * kMaxScratchChannels, 0.0f);
    }
    return result;
}

Steinberg::tresult PLUGIN_API
OpkVst3Processor::canProcessSampleSize(Steinberg::int32 symbolicSampleSize) {
    // The engine is 32-bit float; 64-bit host buffers are converted at the
    // adapter boundary, so both sizes are accepted.
    return symbolicSampleSize == Steinberg::Vst::kSample32 ||
                   symbolicSampleSize == Steinberg::Vst::kSample64
               ? Steinberg::kResultTrue
               : Steinberg::kResultFalse;
}

Steinberg::uint32 PLUGIN_API OpkVst3Processor::getLatencySamples() {
    return plugin_ ? static_cast<Steinberg::uint32>(std::max(0, plugin_->latencySamples())) : 0;
}

Steinberg::tresult PLUGIN_API OpkVst3Processor::setBusArrangements(
    Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numIns,
    Steinberg::Vst::SpeakerArrangement* outputs, Steinberg::int32 numOuts) {
    if (!plugin_) return Steinberg::kResultFalse;
    if (numIns != getBusCount(Steinberg::Vst::kAudio, Steinberg::Vst::kInput) ||
        numOuts != getBusCount(Steinberg::Vst::kAudio, Steinberg::Vst::kOutput)) {
        return Steinberg::kResultFalse;
    }
    const bool declared = busCount_ > 0;

    Steinberg::int32 mainInChannels = -1;
    for (Steinberg::int32 i = 0; i < numIns; ++i) {
        auto* bus = Steinberg::FCast<Steinberg::Vst::AudioBus>(audioInputs.at(i));
        if (!bus) return Steinberg::kResultFalse;
        const Steinberg::int32 channels = Steinberg::Vst::SpeakerArr::getChannelCount(inputs[i]);
        const opk::BusInfo info = declared ? inputBusInfos_[static_cast<std::size_t>(i)] : opk::BusInfo{};
        const int minChannels = declared ? info.minChannels : 1;
        const int maxChannels = declared ? info.maxChannels : 2;
        if (channels < minChannels || channels > maxChannels) return Steinberg::kResultFalse;
        if (!declared || info.kind == opk::BusKind::Main) mainInChannels = channels;
        bus->setArrangement(inputs[i]);
        if (!declared) bus->setName(channels == 1 ? STR16("Mono In") : STR16("Stereo In"));
    }

    for (Steinberg::int32 o = 0; o < numOuts; ++o) {
        auto* bus = Steinberg::FCast<Steinberg::Vst::AudioBus>(audioOutputs.at(o));
        if (!bus) return Steinberg::kResultFalse;
        const Steinberg::int32 channels = Steinberg::Vst::SpeakerArr::getChannelCount(outputs[o]);
        const opk::BusInfo info = declared ? outputBusInfos_[static_cast<std::size_t>(o)] : opk::BusInfo{};
        const int minChannels = declared ? info.minChannels : 1;
        const int maxChannels = declared ? info.maxChannels : 2;
        if (channels < minChannels || channels > maxChannels) return Steinberg::kResultFalse;
        // The main path is symmetric: what comes in must be able to come out.
        if ((!declared || info.kind == opk::BusKind::Main) && mainInChannels >= 0 &&
            channels != mainInChannels) {
            return Steinberg::kResultFalse;
        }
        bus->setArrangement(outputs[o]);
        if (!declared) bus->setName(channels == 1 ? STR16("Mono Out") : STR16("Stereo Out"));
    }
    return Steinberg::kResultOk;
}

//------------------------------------------------------------------------
Steinberg::tresult PLUGIN_API OpkVst3Processor::process(Steinberg::Vst::ProcessData& data) {
    OPK_PROFILE_SCOPE("OpkVst3Processor::process");

    if (!plugin_ || data.numSamples <= 0 || data.numOutputs <= 0) return Steinberg::kResultOk;
    const bool sample64 = data.symbolicSampleSize == Steinberg::Vst::kSample64;
    if (!sample64 && data.symbolicSampleSize != Steinberg::Vst::kSample32) {
        return Steinberg::kResultFalse;
    }
    // setupProcessing sizes the scratch/silence buffers this call needs. A
    // host that exceeds the negotiated block size is rejected instead of
    // overrunning them.
    if (data.numSamples > maxBlockSize_ || silenceIn_.empty() || silenceOut_.empty()) {
        return Steinberg::kResultFalse;
    }
    if (sample64 && data.outputs[0].numChannels > 2) return Steinberg::kResultFalse;

    events_.clear();

    // 1. Parameter automation -> sample-accurate OPK events.
    if (auto* changes = data.inputParameterChanges) {
        const Steinberg::int32 parameterCount = changes->getParameterCount();
        for (Steinberg::int32 i = 0; i < parameterCount; ++i) {
            auto* queue = changes->getParameterData(i);
            if (!queue) continue;

            // Program selector automation: applied on the audio thread with no
            // host notifications (the host sent the value itself).
            if (queue->getParameterId() == kProgramChangeTag) {
                Steinberg::int32 offset = 0;
                Steinberg::Vst::ParamValue value = 0.0;
                const Steinberg::int32 points = queue->getPointCount();
                if (points > 0 &&
                    queue->getPoint(points - 1, offset, value) == Steinberg::kResultTrue) {
                    SingleComponentEffect::setParamNormalized(kProgramChangeTag, value);
                    applyHostProgramChange(value, false);
                }
                continue;
            }

            const opk::ParamIndex index = findParam(queue->getParameterId());
            if (index == opk::kInvalidParam) continue;

            const Steinberg::int32 pointCount = queue->getPointCount();
            for (Steinberg::int32 p = 0; p < pointCount; ++p) {
                Steinberg::int32 sampleOffset = 0;
                Steinberg::Vst::ParamValue value = 0.0;
                if (queue->getPoint(p, sampleOffset, value) != Steinberg::kResultTrue) continue;

                opk::Event event;
                event.type = opk::EventType::ParamValue;
                event.sampleOffset = sampleOffset;
                event.param = index;
                event.value = static_cast<float>(value);
                events_.add(event);
                // Keep the host-visible parameter cache in step with
                // automation that arrives in the process queue; otherwise
                // getParamNormalized() reports stale values until the next
                // edit. The base call only updates the cache: paramChanged()
                // and the UI mirror are handled above/below without the
                // edit-controller side effects.
                SingleComponentEffect::setParamNormalized(tagForParam(index), value);
                markUiParamChange(index, static_cast<float>(value));
            }
        }
    }

    // 2. Note / MIDI events.
    if (auto* list = data.inputEvents) {
        const Steinberg::int32 eventCount = list->getEventCount();
        for (Steinberg::int32 i = 0; i < eventCount; ++i) {
            Steinberg::Vst::Event vstEvent{};
            if (list->getEvent(i, vstEvent) != Steinberg::kResultOk) continue;

            opk::Event event;
            event.sampleOffset = vstEvent.sampleOffset;
            switch (vstEvent.type) {
            case Steinberg::Vst::Event::kNoteOnEvent:
                // MIDI semantics: a note-on at velocity 0 is a note-off.
                event.type = vstEvent.noteOn.velocity > 0.0f ? opk::EventType::NoteOn
                                                             : opk::EventType::NoteOff;
                event.note = vstEvent.noteOn.pitch;
                event.value = vstEvent.noteOn.velocity;
                event.channel = static_cast<std::uint8_t>(vstEvent.noteOn.channel & 0x0F);
                events_.add(event);
                break;
            case Steinberg::Vst::Event::kNoteOffEvent:
                event.type = opk::EventType::NoteOff;
                event.note = vstEvent.noteOff.pitch;
                event.value = vstEvent.noteOff.velocity;
                event.channel = static_cast<std::uint8_t>(vstEvent.noteOff.channel & 0x0F);
                events_.add(event);
                break;
            case Steinberg::Vst::Event::kLegacyMIDICCOutEvent:
                event.type = opk::EventType::Midi;
                event.midi = {
                    static_cast<std::uint8_t>(
                        0xB0 | (static_cast<std::uint8_t>(vstEvent.midiCCOut.channel) & 0x0F)),
                    vstEvent.midiCCOut.controlNumber,
                    static_cast<std::uint8_t>(vstEvent.midiCCOut.value)};
                events_.add(event);
                break;
            default:
                break;
            }
        }
    }

    // 2b. On-screen keyboard notes queued by the UI thread.
    opk::Event uiEvent[32];
    int uiCount = 0;
    while ((uiCount = uiEvents_.pop(uiEvent, 32)) > 0) {
        for (int i = 0; i < uiCount; ++i) events_.add(uiEvent[i]);
    }

    // 2c. Modulation offsets become parameter events for this block.
    opk::applyModulation(*plugin_, events_, static_cast<int>(data.numSamples),
                         processSetup.sampleRate);

    events_.sortBySampleOffset();
    // Latch the overflow count for the UI tick: a host that sends more
    // events than the fixed list holds should be visible, not silent.
    droppedEvents_.store(events_.dropped(), std::memory_order_relaxed);

    // 3. Audio buffers. OPK processes in place, so every output bus starts as a
    // copy of the matching input bus (or silence). 64-bit host buffers are
    // converted into the float scratch area here and back after process().
    const int inBuses = data.numInputs;
    const int outBuses = data.numOutputs;
    if (inBuses + outBuses > kMaxHostBuses) return Steinberg::kResultFalse;
    if (sample64 && data.numSamples > maxBlockSize_) return Steinberg::kResultFalse;

    // Hosts may leave individual channel pointers null on an inactive bus.
    // The plugin always gets a valid channel view; null channels read silence
    // and write into a discarded buffer.
    std::fill(silenceIn_.begin(), silenceIn_.end(), 0.0f);
    std::fill(silenceOut_.begin(), silenceOut_.end(), 0.0f);

    int scratchBus = 0;
    for (int b = 0; b < inBuses; ++b) {
        const Steinberg::Vst::AudioBusBuffers& bus = data.inputs[b];
        if (bus.numChannels > 2) return Steinberg::kResultFalse;
        if (sample64) {
            float** dst = &scratchChannels_[scratchBus * 2];
            ++scratchBus;
            for (Steinberg::int32 channel = 0; channel < bus.numChannels; ++channel) {
                const double* source =
                    bus.channelBuffers64 ? bus.channelBuffers64[channel] : nullptr;
                for (Steinberg::int32 i = 0; i < data.numSamples; ++i) {
                    dst[channel][i] = source ? static_cast<float>(source[i]) : 0.0f;
                }
            }
            inputBlocks_[static_cast<std::size_t>(b)] =
                opk::AudioBlock{dst, bus.numChannels, static_cast<int>(data.numSamples)};
        } else {
            float** source = bus.channelBuffers32;
            for (Steinberg::int32 channel = 0; channel < bus.numChannels; ++channel) {
                const std::size_t slot = static_cast<std::size_t>(b * 2 + channel);
                inputChannelPtrs_[b][channel] =
                    (source != nullptr && source[channel] != nullptr)
                        ? source[channel]
                        : silenceIn_.data() + slot * static_cast<std::size_t>(maxBlockSize_);
            }
            inputBlocks_[static_cast<std::size_t>(b)] = opk::AudioBlock{
                inputChannelPtrs_[b], bus.numChannels, static_cast<int>(data.numSamples)};
        }
    }

    for (int b = 0; b < outBuses; ++b) {
        const Steinberg::Vst::AudioBusBuffers& bus = data.outputs[b];
        if (bus.numChannels > 2) return Steinberg::kResultFalse;
        const bool hasInput = b < inBuses;
        if (sample64) {
            float** dst = &scratchChannels_[scratchBus * 2];
            ++scratchBus;
            double** source = hasInput ? data.inputs[b].channelBuffers64 : nullptr;
            const int sourceChannels = hasInput ? data.inputs[b].numChannels : 0;
            for (Steinberg::int32 channel = 0; channel < bus.numChannels; ++channel) {
                for (Steinberg::int32 i = 0; i < data.numSamples; ++i) {
                    dst[channel][i] = (source && channel < sourceChannels && source[channel])
                                          ? static_cast<float>(source[channel][i])
                                          : 0.0f;
                }
            }
            outputBlocks_[static_cast<std::size_t>(b)] =
                opk::AudioBlock{dst, bus.numChannels, static_cast<int>(data.numSamples)};
        } else {
            float** dst = bus.channelBuffers32;
            for (Steinberg::int32 channel = 0; channel < bus.numChannels; ++channel) {
                const std::size_t slot = static_cast<std::size_t>(b * 2 + channel);
                outputChannelPtrs_[b][channel] =
                    (dst != nullptr && dst[channel] != nullptr)
                        ? dst[channel]
                        : silenceOut_.data() + slot * static_cast<std::size_t>(maxBlockSize_);
            }
            outputBlocks_[static_cast<std::size_t>(b)] = opk::AudioBlock{
                outputChannelPtrs_[b], bus.numChannels, static_cast<int>(data.numSamples)};

            float** source = hasInput ? data.inputs[b].channelBuffers32 : nullptr;
            const int sourceChannels = hasInput ? data.inputs[b].numChannels : 0;
            for (Steinberg::int32 channel = 0; channel < bus.numChannels; ++channel) {
                float* target = outputChannelPtrs_[b][channel];
                if (source && channel < sourceChannels && source[channel]) {
                    if (source[channel] != target) {
                        std::memcpy(target, source[channel],
                                    sizeof(float) * static_cast<std::size_t>(data.numSamples));
                    }
                } else {
                    std::memset(target, 0,
                                sizeof(float) * static_cast<std::size_t>(data.numSamples));
                }
            }
        }
        data.outputs[b].silenceFlags = 0;
    }

    // A null main output buffer means there is nowhere to write: skip the
    // render (the old single-bus behavior) instead of handing the plugin an
    // invalid output block.
    if (outputBlocks_[0].channels == nullptr) return Steinberg::kResultOk;

    // 4. Context and process.
    opk::ProcessContext context;
    context.sampleRate = processSetup.sampleRate;
    context.maxBlockSize = static_cast<int>(processSetup.maxSamplesPerBlock);
    context.processMode = processSetup.processMode == Steinberg::Vst::ProcessModes::kOffline
                              ? opk::ProcessMode::Offline
                              : opk::ProcessMode::Realtime;

    if (auto* pc = data.processContext) {
        context.samplePosition = static_cast<std::int64_t>(pc->projectTimeSamples);
        context.transport.playing = (pc->state & Steinberg::Vst::ProcessContext::kPlaying) != 0;
        context.transport.bpm = pc->tempo;
        context.transport.ppqPosition = pc->projectTimeMusic;
        context.transport.timeSigNumerator = static_cast<int>(pc->timeSigNumerator);
        context.transport.timeSigDenominator = static_cast<int>(pc->timeSigDenominator);
    }

    const opk::AudioBuses buses{
        std::span<const opk::AudioBlock>(inputBlocks_.data(), static_cast<std::size_t>(inBuses)),
        std::span<const opk::AudioBlock>(outputBlocks_.data(), static_cast<std::size_t>(outBuses))};
    plugin_->processBuses(context, buses, events_.view());

    // Plugin-generated parameter changes (MIDI learn, macros) go to the host
    // through the output parameter queue - the RT-safe VST3 path. The host then
    // relays them to the controller, so automation and the editor follow.
    if (opk::ParamChangeQueue* changes = plugin_->paramChanges()) {
        if (auto* outputChanges = data.outputParameterChanges) {
            opk::ParamChange change;
            while (changes->pop(change) && change.index >= 0 && change.index < bindingCount_) {
                const Steinberg::Vst::ParamID tag = tagForParam(change.index);
                Steinberg::int32 queueIndex = 0;
                Steinberg::Vst::IParamValueQueue* queue =
                    outputChanges->addParameterData(tag, queueIndex);
                if (!queue) break;
                Steinberg::int32 pointIndex = 0;
                queue->addPoint(0, change.normalised, pointIndex);
                // The plugin already knows this value: update the adapter's
                // cache and the UI mirror without re-entering the plugin.
                // paramChanged() does message-thread work (undo history,
                // shared-memory setup) and this runs on the audio thread.
                SingleComponentEffect::setParamNormalized(tag, change.normalised);
                markUiParamChange(change.index, change.normalised);
            }
        }
    }

    if (sample64) {
        for (int b = 0; b < outBuses; ++b) {
            double** destination = data.outputs[b].channelBuffers64;
            if (!destination) continue;
            const opk::AudioBlock& block = outputBlocks_[static_cast<std::size_t>(b)];
            for (int channel = 0; channel < block.numChannels; ++channel) {
                if (destination[channel] == nullptr) continue;
                for (Steinberg::int32 i = 0; i < data.numSamples; ++i) {
                    destination[channel][i] = static_cast<double>(block.channels[channel][i]);
                }
            }
        }
    }

    return Steinberg::kResultOk;
}

//------------------------------------------------------------------------
bool OpkVst3Processor::serializeState() noexcept {
    if (!plugin_) return false;
    state_.resize(kStateCapacity);
    opk::StateWriter writer(state_);

    const bool headerOk =
        writer.writeU32(kAdapterMagic) && writer.writeU16(kAdapterVersion) && writer.writeU16(0) &&
        writer.writeU32(static_cast<std::uint32_t>(plugin_->currentProgram()));
    if (!headerOk) return false;

    plugin_->saveState(writer);
    if (!writer.finalize()) return false;
    state_.resize(writer.bytesWritten());
    return true;
}

bool OpkVst3Processor::deserializeState() noexcept {
    if (!plugin_) return false;
    opk::StateReader reader{std::span<const std::byte>(state_)};
    if (!reader.ok()) return false;

    std::uint32_t magic = 0;
    std::uint16_t version = 0;
    std::uint16_t reserved = 0;
    if (!reader.readU32(magic) || magic != kAdapterMagic) return false;
    if (!reader.readU16(version) || version > kAdapterVersion) return false;
    if (!reader.readU16(reserved)) return false;

    if (version >= 2) {
        std::uint32_t program = 0;
        if (!reader.readU32(program)) return false;
        // Select first so currentProgram() is right; loadState then restores
        // the exact values of the saved state.
        if (program < static_cast<std::uint32_t>(plugin_->numPrograms())) {
            plugin_->setProgram(static_cast<int>(program));
        }
    }
    return plugin_->loadState(reader);
}

bool OpkVst3Processor::savePresetFile(const std::string& path) noexcept {
    if (!plugin_ || path.empty()) return false;
    if (!serializeState()) return false;

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const auto write = [&out](const void* data, std::size_t size) {
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    };
    const std::uint32_t magic = kPresetMagic;
    const std::uint16_t version = kPresetVersion;
    const std::uint16_t reserved = 0;
    const std::uint32_t uniqueId = plugin_->info().uniqueId;
    const std::uint32_t size = static_cast<std::uint32_t>(state_.size());
    write(&magic, sizeof(magic));
    write(&version, sizeof(version));
    write(&reserved, sizeof(reserved));
    write(&uniqueId, sizeof(uniqueId));
    write(&size, sizeof(size));
    write(state_.data(), state_.size());
    return out.good();
}

bool OpkVst3Processor::loadPresetFile(const std::string& path) noexcept {
    if (!plugin_ || path.empty()) return false;

    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::uint32_t magic = 0;
    std::uint16_t version = 0;
    std::uint16_t reserved = 0;
    std::uint32_t uniqueId = 0;
    std::uint32_t size = 0;
    in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
    in.read(reinterpret_cast<char*>(&version), sizeof(version));
    in.read(reinterpret_cast<char*>(&reserved), sizeof(reserved));
    in.read(reinterpret_cast<char*>(&uniqueId), sizeof(uniqueId));
    in.read(reinterpret_cast<char*>(&size), sizeof(size));
    // A preset from another plugin would be misread by loadState: refuse it.
    if (!in || magic != kPresetMagic || version > kPresetVersion) return false;
    if (uniqueId != plugin_->info().uniqueId) return false;
    if (size == 0 || size > kMaxHostState) return false;

    state_.resize(size);
    in.read(reinterpret_cast<char*>(state_.data()), static_cast<std::streamsize>(size));
    if (!in) return false;
    const int previousLatency = plugin_->latencySamples();
    if (!deserializeState()) return false;
    notifyLatencyChanged(previousLatency);

    syncParametersFromPlugin();
    notifyHostParameterValuesChanged();
    if (getProgramList(kProgramListId) != nullptr) {
        notifyProgramListChange(kProgramListId, plugin_->currentProgram());
    }
    setDirty(false);
    return true;
}

Steinberg::tresult PLUGIN_API OpkVst3Processor::getState(Steinberg::IBStream* stream) {
    if (!stream || !plugin_) return Steinberg::kInvalidArgument;
    if (!serializeState()) return Steinberg::kResultFalse;

    Steinberg::int32 written = 0;
    if (stream->write(state_.data(), static_cast<Steinberg::int32>(state_.size()), &written) !=
            Steinberg::kResultOk ||
        written != static_cast<Steinberg::int32>(state_.size())) {
        return Steinberg::kResultFalse;
    }
    setDirty(false);
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API OpkVst3Processor::setState(Steinberg::IBStream* stream) {
    if (!stream || !plugin_) return Steinberg::kInvalidArgument;

    state_.clear();
    std::array<std::byte, 4096> chunk{};
    for (;;) {
        Steinberg::int32 read = 0;
        const Steinberg::tresult result =
            stream->read(chunk.data(), static_cast<Steinberg::int32>(chunk.size()), &read);
        if (read > 0) {
            if (state_.size() + static_cast<std::size_t>(read) > kMaxHostState) {
                return Steinberg::kResultFalse;
            }
            state_.insert(state_.end(), chunk.begin(), chunk.begin() + read);
        }
        if (result != Steinberg::kResultOk || read == 0) break;
    }

    const int previousLatency = plugin_->latencySamples();
    if (!deserializeState()) return Steinberg::kResultFalse;
    notifyLatencyChanged(previousLatency);

    syncParametersFromPlugin();
    setDirty(false);
    return Steinberg::kResultOk;
}

//------------------------------------------------------------------------
void OpkVst3Processor::notifyLatencyChanged(int previousLatency) noexcept {
    if (!plugin_ || plugin_->latencySamples() == previousLatency) return;
    if (auto* handler = getComponentHandler())
        handler->restartComponent(Steinberg::Vst::kLatencyChanged);
}

void OpkVst3Processor::notifyHostParameterValuesChanged() noexcept {
    if (auto* handler = getComponentHandler()) {
        handler->restartComponent(Steinberg::Vst::kParamValuesChanged);
    }
}

Steinberg::tresult PLUGIN_API OpkVst3Processor::programDataSupported(
    Steinberg::Vst::ProgramListID listId) {
    return plugin_ && listId == kProgramListId && plugin_->numPrograms() > 0
               ? Steinberg::kResultTrue
               : Steinberg::kResultFalse;
}

Steinberg::tresult PLUGIN_API OpkVst3Processor::getProgramData(
    Steinberg::Vst::ProgramListID listId, Steinberg::int32 programIndex,
    Steinberg::IBStream* data) {
    if (!plugin_ || !data || listId != kProgramListId) return Steinberg::kResultFalse;
    if (programIndex < 0 || programIndex >= plugin_->numPrograms()) {
        return Steinberg::kResultFalse;
    }

    // Serialise the program without touching the live instance when the
    // plugin supports it; otherwise load it, save, and put the previous one
    // back so a query does not change what the user hears or edits.
    bool ok = false;
    state_.resize(kStateCapacity);
    {
        opk::StateWriter writer(state_);
        const bool headerOk =
            writer.writeU32(kAdapterMagic) && writer.writeU16(kAdapterVersion) &&
            writer.writeU16(0) && writer.writeU32(static_cast<std::uint32_t>(programIndex));
        if (headerOk && plugin_->saveProgramState(programIndex, writer) && writer.finalize()) {
            state_.resize(writer.bytesWritten());
            ok = true;
        }
    }
    if (!ok) {
        const int previous = plugin_->currentProgram();
        plugin_->setProgram(programIndex);
        ok = serializeState();
        plugin_->setProgram(previous);
        if (!ok) return Steinberg::kResultFalse;
    }

    Steinberg::int32 written = 0;
    if (data->write(state_.data(), static_cast<Steinberg::int32>(state_.size()), &written) !=
            Steinberg::kResultOk ||
        written != static_cast<Steinberg::int32>(state_.size())) {
        return Steinberg::kResultFalse;
    }
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API OpkVst3Processor::setProgramData(
    Steinberg::Vst::ProgramListID listId, Steinberg::int32 programIndex,
    Steinberg::IBStream* data) {
    if (!plugin_ || !data || listId != kProgramListId) return Steinberg::kResultFalse;
    if (programIndex < 0 || programIndex >= plugin_->numPrograms()) {
        return Steinberg::kResultFalse;
    }

    state_.clear();
    std::array<std::byte, 4096> chunk{};
    for (;;) {
        Steinberg::int32 read = 0;
        const Steinberg::tresult result =
            data->read(chunk.data(), static_cast<Steinberg::int32>(chunk.size()), &read);
        if (read > 0) {
            if (state_.size() + static_cast<std::size_t>(read) > kMaxHostState) {
                return Steinberg::kResultFalse;
            }
            state_.insert(state_.end(), chunk.begin(), chunk.begin() + read);
        }
        if (result != Steinberg::kResultOk || read == 0) break;
    }

    const int previousLatency = plugin_->latencySamples();
    if (!deserializeState()) return Steinberg::kResultFalse;
    notifyLatencyChanged(previousLatency);
    syncParametersFromPlugin();
    notifyHostParameterValuesChanged();
    return Steinberg::kResultOk;
}

//------------------------------------------------------------------------
Steinberg::tresult PLUGIN_API OpkVst3Processor::setParamNormalized(
    Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value) {
    const Steinberg::tresult result = SingleComponentEffect::setParamNormalized(tag, value);
    // The program selector is an adapter parameter, not an OPK one.
    if (tag == kProgramChangeTag) {
        applyHostProgramChange(value, true);
        return result;
    }
    if (plugin_) {
        const opk::ParamIndex index = findParam(tag);
        if (index != opk::kInvalidParam) {
            const int previousLatency = plugin_->latencySamples();
            plugin_->paramChanged(index,
                                  plugin_->params().denormalise(index, static_cast<float>(value)));
            notifyLatencyChanged(previousLatency);
            markUiParamChange(index, static_cast<float>(value));
        }
    }
    return result;
}

//------------------------------------------------------------------------
Steinberg::IPlugView* PLUGIN_API OpkVst3Processor::createView(Steinberg::FIDString name)
{
#if defined(_WIN32)
    if (name && std::strcmp(name, Steinberg::Vst::ViewType::kEditor) == 0) {
        return new opk::win::WebView2View(this);
    }
#else
    (void) name;
#endif
    return nullptr;
}

//------------------------------------------------------------------------
bool OpkVst3Processor::uiCustomProtocol() const
{
    return plugin_ && plugin_->uiUsesCustomProtocol();
}

bool OpkVst3Processor::uiHandleRawMessage(std::string_view json)
{
    return plugin_ && plugin_->uiHandleRawMessage(json);
}

void OpkVst3Processor::uiPumpRawMessages(std::vector<std::string>& out)
{
    if (plugin_) plugin_->uiPumpRawMessages(out);
}

std::string OpkVst3Processor::uiInitMessage() const
{
    const opk::ParamRegistry& registry = plugin_->params();

    nlohmann::json message;
    message["type"] = "init";
    message["pluginId"] = plugin_->info().uniqueId;
    message["stateVersion"] = 1;

    auto list = nlohmann::json::array();
    for (int i = 0; i < registry.size(); ++i) {
        const opk::ParamInfo& meta = registry.info(i);
        const float value = plugin_->paramValue(i);
        list.push_back({
            {"id", std::string(meta.id)},
            {"name", std::string(meta.name)},
            {"unit", std::string(meta.unit)},
            {"min", meta.min},
            {"max", meta.max},
            {"default", meta.defaultValue},
            {"value", value},
            {"normalized", registry.normalise(i, value)},
            {"skew", meta.skew},
        });
    }
    message["params"] = std::move(list);

    const opk::MeterRegistry& meters = plugin_->meters();
    auto meterList = nlohmann::json::array();
    for (int i = 0; i < meters.size(); ++i) {
        const opk::MeterInfo& meta = meters.info(i);
        meterList.push_back({
            {"id", std::string(meta.id)},
            {"name", std::string(meta.name)},
            {"unit", std::string(meta.unit)},
            {"min", meta.min},
            {"max", meta.max},
        });
    }
    message["meters"] = std::move(meterList);

    // Optional program (preset) list.
    auto programs = nlohmann::json::array();
    for (int i = 0; i < plugin_->numPrograms(); ++i) {
        const char* name = plugin_->programName(i);
        programs.push_back(name != nullptr ? name : "");
    }
    if (!programs.empty()) {
        message["programs"] = std::move(programs);
        message["program"] = plugin_->currentProgram();
    }

    // Optional plugin-specific UI payload (IR name/envelope, ...).
    if (const std::string extra = plugin_->uiStateJson(); !extra.empty()) {
        auto parsed = nlohmann::json::parse(extra, nullptr, false);
        if (!parsed.is_discarded()) message["plugin"] = std::move(parsed);
    }

    return message.dump();
}

std::string OpkVst3Processor::uiTickMessage()
{
    // A plugin action produced a one-shot message: deliver it this tick.
    if (!pendingUiMessage_.empty()) {
        std::string message = std::move(pendingUiMessage_);
        pendingUiMessage_.clear();
        return message;
    }

    const opk::MeterRegistry& meters = plugin_->meters();

    nlohmann::json message;
    message["type"] = "meters";
    auto values = nlohmann::json::object();
    for (int i = 0; i < meters.size(); ++i) {
        const opk::MeterInfo& meta = meters.info(i);
        values[std::string(meta.id)] = meters.value(i);
    }
    message["values"] = std::move(values);

    // Host automation since the last tick: one bit per changed parameter.
    auto changed = nlohmann::json::array();
    for (std::size_t word = 0; word < uiDirty_.size(); ++word) {
        std::uint32_t bits = uiDirty_[word].exchange(0, std::memory_order_relaxed);
        while (bits != 0) {
            const unsigned bit = std::countr_zero(bits);
            bits &= bits - 1;
            const opk::ParamIndex index = static_cast<opk::ParamIndex>(word * 32 + bit);
            if (index >= bindingCount_) continue;
            const float normalized =
                uiValues_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
            changed.push_back({
                {"id", std::string(plugin_->params().info(index).id)},
                {"normalized", normalized},
                {"value", plugin_->paramValue(index)},
            });
        }
    }
    message["changed"] = std::move(changed);

    // Events the fixed-size list had to reject last block (host overload).
    if (const int dropped = droppedEvents_.load(std::memory_order_relaxed); dropped > 0) {
        message["droppedEvents"] = dropped;
    }

    // Optional waveform snapshot for scope/spectrum/stereo visualisers.
    constexpr int kScopeFrames = 256;
    if (opk::Scope* scope = plugin_->scope()) {
        std::array<float, kScopeFrames * 2> frames {};
        const int count = scope->read(frames.data(), kScopeFrames);
        auto data = nlohmann::json::array();
        for (int i = 0; i < count * 2; ++i) {
            // 3 decimals is plenty for a visualiser and keeps the JSON small.
            data.push_back(std::round(frames[static_cast<std::size_t>(i)] * 1000.0f) / 1000.0f);
        }
        message["scope"] = { { "frames", count }, { "data", std::move(data) } };
    }

    // Optional frequency response (log-frequency grid, dB gain).
    if (opk::ResponseCurve* response = plugin_->response()) {
        auto points = nlohmann::json::array();
        for (int i = 0; i < response->pointCount(); ++i) {
            points.push_back({
                std::round(response->frequency(i) * 10.0f) / 10.0f,
                std::round(response->gainDb(i) * 10.0f) / 10.0f,
            });
        }
        message["response"] = { { "points", std::move(points) } };
    }
    return message.dump();
}

void OpkVst3Processor::markUiParamChange(opk::ParamIndex index, float normalized) noexcept
{
    if (index < 0 || index >= bindingCount_) return;
    uiValues_[static_cast<std::size_t>(index)].store(normalized, std::memory_order_relaxed);
    uiDirty_[static_cast<std::size_t>(index) / 32].fetch_or(
        1u << (static_cast<unsigned>(index) % 32), std::memory_order_relaxed);
}

void OpkVst3Processor::uiParamBegin(std::string_view paramId)
{
    const opk::ParamIndex index = plugin_->params().find(paramId);
    if (index == opk::kInvalidParam) return;
    beginEdit(tagForParam(index));
}

void OpkVst3Processor::uiParamSet(std::string_view paramId, float normalizedValue)
{
    const opk::ParamIndex index = plugin_->params().find(paramId);
    if (index == opk::kInvalidParam) return;
    const Steinberg::Vst::ParamID tag = tagForParam(index);
    setParamNormalized(tag, normalizedValue);
    performEdit(tag, normalizedValue);
}

void OpkVst3Processor::uiParamEnd(std::string_view paramId)
{
    const opk::ParamIndex index = plugin_->params().find(paramId);
    if (index == opk::kInvalidParam) return;
    endEdit(tagForParam(index));
}

void OpkVst3Processor::uiNoteOn(int note, float velocity)
{
    opk::Event event;
    event.type = opk::EventType::NoteOn;
    event.note = static_cast<std::int16_t>(note);
    event.value = velocity;
    uiEvents_.push(event);
}

void OpkVst3Processor::uiNoteOff(int note)
{
    opk::Event event;
    event.type = opk::EventType::NoteOff;
    event.note = static_cast<std::int16_t>(note);
    uiEvents_.push(event);
}

void OpkVst3Processor::uiAction(std::string_view actionId, std::string_view payload,
                                bool wantsFile)
{
    // User preset files: the adapter owns the state chunk and the plugin
    // identity, so save/load needs nothing from the plugin.
    if (actionId == "preset.save" || actionId == "preset.load") {
        const bool saving = actionId == "preset.save";
        std::string path(payload);
        if (wantsFile) path = saving ? chooseSaveFileDialog() : chooseFileDialog();
        if (path.empty()) return; // cancelled

        const bool ok = saving ? savePresetFile(path) : loadPresetFile(path);

        nlohmann::json message;
        message["type"] = "plugin.state";
        message["data"] = nlohmann::json::object();
        message["data"]["preset"] = path;
        message["data"]["saved"] = saving && ok;
        message["data"]["loaded"] = !saving && ok;
        if (!ok) {
            message["data"]["error"] =
                saving ? "could not save preset" : "could not load preset";
        }
        pendingUiMessage_ = message.dump();
        return;
    }

    // Program recall is generic: the adapter owns host parameter resync.
    if (actionId == "program.set") {
        plugin_->setProgram(std::atoi(std::string(payload).c_str()));
        syncParametersFromPlugin();
        notifyHostParameterValuesChanged();
        if (getProgramList(kProgramListId) != nullptr) {
            notifyProgramListChange(kProgramListId, plugin_->currentProgram());
        }

        nlohmann::json message;
        message["type"] = "plugin.state";
        message["data"] = nlohmann::json::object();
        auto programs = nlohmann::json::array();
        for (int i = 0; i < plugin_->numPrograms(); ++i) {
            const char* name = plugin_->programName(i);
            programs.push_back(name != nullptr ? name : "");
        }
        message["programs"] = std::move(programs);
        message["program"] = plugin_->currentProgram();
        pendingUiMessage_ = message.dump();
        return;
    }

    std::string actionPayload(payload);
    if (wantsFile) {
        actionPayload = payload == "folder" ? chooseFolderDialog() : chooseFileDialog(std::string(payload));
        if (actionPayload.empty()) return; // cancelled
    }

    const std::string state = plugin_->uiAction(actionId, actionPayload);
    // A plugin action may have changed parameters itself (tap tempo, half /
    // double time): push them back to the host and the UI.
    syncParametersFromPlugin();
    if (state.empty()) return;
    // Plugin-owned state (pattern, feel, presets, sample slots) is not covered
    // by parameter edits: tell hosts that support it that the project is dirty.
    if (actionId != "ui.refresh") setDirty(true);

    nlohmann::json message;
    message["type"] = "plugin.state";
    auto parsed = nlohmann::json::parse(state, nullptr, false);
    message["data"] = parsed.is_discarded() ? nlohmann::json(state) : std::move(parsed);
    pendingUiMessage_ = message.dump();
}

Steinberg::Vst::ParamID OpkVst3Processor::tagForParam(opk::ParamIndex index) const noexcept
{
    if (index < 0 || index >= bindingCount_) return 0;
    return tagsByIndex_[static_cast<std::size_t>(index)];
}

//------------------------------------------------------------------------
opk::ParamIndex OpkVst3Processor::findParam(Steinberg::Vst::ParamID tag) const noexcept {
    int low = 0;
    int high = bindingCount_ - 1;
    while (low <= high) {
        const int mid = (low + high) / 2;
        const ParamBinding& binding = bindings_[static_cast<std::size_t>(mid)];
        if (binding.vstId == tag) return binding.index;
        if (binding.vstId < tag) {
            low = mid + 1;
        } else {
            high = mid - 1;
        }
    }
    return opk::kInvalidParam;
}

void OpkVst3Processor::syncParametersFromPlugin() noexcept {
    for (int i = 0; i < bindingCount_; ++i) {
        const ParamBinding& binding = bindings_[static_cast<std::size_t>(i)];
        if (auto* parameter = parameters.getParameter(binding.vstId)) {
            const float plain = plugin_->paramValue(binding.index);
            const float normalized = plugin_->params().normalise(binding.index, plain);
            parameter->setNormalized(normalized);
            markUiParamChange(binding.index, normalized);
        }
    }
    syncProgramChangeParameter();
}

void OpkVst3Processor::syncProgramChangeParameter() noexcept {
    if (!plugin_ || plugin_->numPrograms() <= 0) return;
    if (parameters.getParameter(kProgramChangeTag) == nullptr) return;
    const int count = plugin_->numPrograms();
    const double normalized =
        count > 1 ? static_cast<double>(std::clamp(plugin_->currentProgram(), 0, count - 1)) /
                        static_cast<double>(count - 1)
                  : 0.0;
    SingleComponentEffect::setParamNormalized(kProgramChangeTag, normalized);
}

void OpkVst3Processor::applyHostProgramChange(Steinberg::Vst::ParamValue normalized,
                                              bool notifyHost) noexcept {
    if (!plugin_) return;
    const int count = plugin_->numPrograms();
    if (count <= 0) return;
    const int program = std::clamp(
        static_cast<int>(
            std::lround(normalized * static_cast<Steinberg::Vst::ParamValue>(count - 1))),
        0, count - 1);
    if (program == plugin_->currentProgram()) {
        syncProgramChangeParameter();
        return;
    }
    plugin_->setProgram(program);
    syncParametersFromPlugin();
    if (!notifyHost) return;
    notifyHostParameterValuesChanged();
    if (getProgramList(kProgramListId) != nullptr) {
        notifyProgramListChange(kProgramListId, program);
    }
}

} // namespace opk::vst3
