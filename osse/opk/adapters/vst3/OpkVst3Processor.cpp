#include "OpkVst3Processor.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <span>

#include <nlohmann/json.hpp>

#include "OpkParameter.h"
#include "opk/profile.h"
#include "opk/response.h"
#include "opk/scope.h"
#include "opk/version.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#if defined(_WIN32)
#include "WebView2View.h"

#include <commdlg.h>
#endif

namespace opk::vst3 {
namespace {

// Adapter envelope inside the OPK state chunk:
//   u32 magic "OPKA" | u16 adapterVersion | u16 reserved | plugin payload...
constexpr std::uint32_t kAdapterMagic = 0x414B504FU;
constexpr std::uint16_t kAdapterVersion = 1;
constexpr std::size_t kStateCapacity = 1u << 20;
constexpr std::size_t kMaxHostState = 8u << 20;

#if defined(_WIN32)
std::string toUtf8(const wchar_t* text) {
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string result(static_cast<std::size_t>(size - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), size, nullptr, nullptr);
    return result;
}

// Native open dialog for UI file actions. Empty result means cancelled.
std::string chooseFileDialog() {
    std::vector<wchar_t> path(4096, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter =
        L"Impulse responses (*.wav;*.aif;*.aiff)\0*.wav;*.aif;*.aiff\0"
        L"Audio files (*.wav;*.aif;*.aiff;*.flac;*.ogg)\0*.wav;*.aif;*.aiff;*.flac;*.ogg\0"
        L"All files (*.*)\0*.*\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (::GetOpenFileNameW(&dialog) == FALSE) return {};
    return toUtf8(path.data());
}
#else
std::string chooseFileDialog() { return {}; }
#endif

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
    // Instruments have no audio input: the host feeds notes and takes audio.
    if (!plugin_->info().isInstrument
        && getBusCount(Steinberg::Vst::kAudio, Steinberg::Vst::kInput) == 0) {
        addAudioInput(STR16("Stereo In"), Steinberg::Vst::SpeakerArr::kStereo);
    }
    if (getBusCount(Steinberg::Vst::kAudio, Steinberg::Vst::kOutput) == 0) {
        addAudioOutput(STR16("Stereo Out"), Steinberg::Vst::SpeakerArr::kStereo);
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
    }
    return result;
}

Steinberg::tresult PLUGIN_API
OpkVst3Processor::canProcessSampleSize(Steinberg::int32 symbolicSampleSize) {
    // v0.1 processes 32-bit float only. Hosts honour this and fall back.
    return symbolicSampleSize == Steinberg::Vst::kSample32 ? Steinberg::kResultTrue
                                                           : Steinberg::kResultFalse;
}

Steinberg::uint32 PLUGIN_API OpkVst3Processor::getLatencySamples() {
    return plugin_ ? static_cast<Steinberg::uint32>(std::max(0, plugin_->latencySamples())) : 0;
}

Steinberg::tresult PLUGIN_API OpkVst3Processor::setBusArrangements(
    Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numIns,
    Steinberg::Vst::SpeakerArrangement* outputs, Steinberg::int32 numOuts) {
    if (numOuts != 1) return Steinberg::kResultFalse;

    // Instruments: no audio input, stereo (or mono) output.
    if (numIns == 0 && plugin_->info().isInstrument) {
        auto* outBus = Steinberg::FCast<Steinberg::Vst::AudioBus>(audioOutputs.at(0));
        if (!outBus) return Steinberg::kResultFalse;
        const Steinberg::int32 channels =
            Steinberg::Vst::SpeakerArr::getChannelCount(outputs[0]);
        if (channels != 1 && channels != 2) return Steinberg::kResultFalse;
        outBus->setArrangement(outputs[0]);
        return Steinberg::kResultOk;
    }
    if (numIns != 1) return Steinberg::kResultFalse;

    const Steinberg::int32 inChannels = Steinberg::Vst::SpeakerArr::getChannelCount(inputs[0]);
    const Steinberg::int32 outChannels = Steinberg::Vst::SpeakerArr::getChannelCount(outputs[0]);
    if (inChannels != outChannels || (inChannels != 1 && inChannels != 2)) {
        return Steinberg::kResultFalse;
    }

    auto* inBus = Steinberg::FCast<Steinberg::Vst::AudioBus>(audioInputs.at(0));
    auto* outBus = Steinberg::FCast<Steinberg::Vst::AudioBus>(audioOutputs.at(0));
    if (!inBus || !outBus) return Steinberg::kResultFalse;

    inBus->setArrangement(inputs[0]);
    outBus->setArrangement(outputs[0]);

    if (inChannels == 1) {
        inBus->setName(STR16("Mono In"));
        outBus->setName(STR16("Mono Out"));
    } else {
        inBus->setName(STR16("Stereo In"));
        outBus->setName(STR16("Stereo Out"));
    }
    return Steinberg::kResultOk;
}

//------------------------------------------------------------------------
Steinberg::tresult PLUGIN_API OpkVst3Processor::process(Steinberg::Vst::ProcessData& data) {
    OPK_PROFILE_SCOPE("OpkVst3Processor::process");

    if (!plugin_ || data.numSamples <= 0 || data.numOutputs <= 0) return Steinberg::kResultOk;
    if (data.symbolicSampleSize != Steinberg::Vst::kSample32) return Steinberg::kResultFalse;

    events_.clear();

    // 1. Parameter automation -> sample-accurate OPK events.
    if (auto* changes = data.inputParameterChanges) {
        const Steinberg::int32 parameterCount = changes->getParameterCount();
        for (Steinberg::int32 i = 0; i < parameterCount; ++i) {
            auto* queue = changes->getParameterData(i);
            if (!queue) continue;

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
                event.type = opk::EventType::NoteOn;
                event.note = vstEvent.noteOn.pitch;
                event.value = vstEvent.noteOn.velocity;
                events_.add(event);
                break;
            case Steinberg::Vst::Event::kNoteOffEvent:
                event.type = opk::EventType::NoteOff;
                event.note = vstEvent.noteOff.pitch;
                event.value = vstEvent.noteOff.velocity;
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

    events_.sortBySampleOffset();

    // 3. Audio buffers. OPK processes in place, so make the output hold the
    // input first (hosts may pass distinct buffers).
    const Steinberg::int32 outChannels = data.outputs[0].numChannels;
    float** out = data.outputs[0].channelBuffers32;
    if (!out) return Steinberg::kResultOk;

    const Steinberg::int32 inChannels = data.numInputs > 0 ? data.inputs[0].numChannels : 0;
    float** in = data.numInputs > 0 ? data.inputs[0].channelBuffers32 : nullptr;

    for (Steinberg::int32 channel = 0; channel < outChannels; ++channel) {
        if (channel < inChannels && in && in[channel]) {
            if (in[channel] != out[channel]) {
                std::memcpy(out[channel], in[channel],
                            sizeof(float) * static_cast<std::size_t>(data.numSamples));
            }
        } else {
            std::memset(out[channel], 0, sizeof(float) * static_cast<std::size_t>(data.numSamples));
        }
    }
    data.outputs[0].silenceFlags = 0;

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

    const opk::AudioBlock audio{out, outChannels, static_cast<int>(data.numSamples)};
    plugin_->process(context, audio, events_.view());

    return Steinberg::kResultOk;
}

//------------------------------------------------------------------------
Steinberg::tresult PLUGIN_API OpkVst3Processor::getState(Steinberg::IBStream* stream) {
    if (!stream || !plugin_) return Steinberg::kInvalidArgument;

    state_.resize(kStateCapacity);
    opk::StateWriter writer(state_);

    const bool headerOk =
        writer.writeU32(kAdapterMagic) && writer.writeU16(kAdapterVersion) && writer.writeU16(0);
    if (!headerOk) return Steinberg::kResultFalse;

    plugin_->saveState(writer);
    if (!writer.finalize()) return Steinberg::kResultFalse;

    const Steinberg::int32 size = static_cast<Steinberg::int32>(writer.bytesWritten());
    Steinberg::int32 written = 0;
    if (stream->write(state_.data(), size, &written) != Steinberg::kResultOk || written != size) {
        return Steinberg::kResultFalse;
    }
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

    opk::StateReader reader{std::span<const std::byte>(state_)};
    if (!reader.ok()) return Steinberg::kResultFalse;

    std::uint32_t magic = 0;
    std::uint16_t version = 0;
    std::uint16_t reserved = 0;
    if (!reader.readU32(magic) || magic != kAdapterMagic) return Steinberg::kResultFalse;
    if (!reader.readU16(version) || version > kAdapterVersion) return Steinberg::kResultFalse;
    if (!reader.readU16(reserved)) return Steinberg::kResultFalse;

    if (!plugin_->loadState(reader)) return Steinberg::kResultFalse;

    syncParametersFromPlugin();
    return Steinberg::kResultOk;
}

//------------------------------------------------------------------------
Steinberg::tresult PLUGIN_API OpkVst3Processor::setParamNormalized(
    Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value) {
    const Steinberg::tresult result = SingleComponentEffect::setParamNormalized(tag, value);
    if (plugin_) {
        const opk::ParamIndex index = findParam(tag);
        if (index != opk::kInvalidParam) {
            plugin_->paramChanged(index,
                                  plugin_->params().denormalise(index, static_cast<float>(value)));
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
    // Program recall is generic: the adapter owns host parameter resync.
    if (actionId == "program.set") {
        plugin_->setProgram(std::atoi(std::string(payload).c_str()));
        syncParametersFromPlugin();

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
        actionPayload = chooseFileDialog();
        if (actionPayload.empty()) return; // cancelled
    }

    const std::string state = plugin_->uiAction(actionId, actionPayload);
    // A plugin action may have changed parameters itself (tap tempo, half /
    // double time): push them back to the host and the UI.
    syncParametersFromPlugin();
    if (state.empty()) return;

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
}

} // namespace opk::vst3
