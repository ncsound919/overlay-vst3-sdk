// VST3 hosting backend for the OPK app host: module scan, instance creation,
// processing and state round-trip on top of the Steinberg SDK hosting helpers.

#include "opk/app/plugin_host.h"
#include "opk/spsc_queue.h"

#include "public.sdk/source/common/commonstringconvert.h"

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace opk::app {
namespace {

namespace Hosting = VST3::Hosting;
using Steinberg::int32;
using Steinberg::IPtr;
using Steinberg::kResultOk;
using Steinberg::MemoryStream;

// One process-wide IHostApplication shared by every hosted plugin.
IPtr<Steinberg::Vst::HostApplication> hostApplication() {
    static IPtr<Steinberg::Vst::HostApplication> instance =
        Steinberg::owned(new Steinberg::Vst::HostApplication());
    return instance;
}

bool fail(std::string* error, const std::string& message) {
    if (error != nullptr) *error = message;
    return false;
}

bool endsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

void collectModules(const std::string& path, std::vector<std::string>& modules) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        // A .vst3 bundle is a directory: add it, do not descend into it.
        if (endsWith(path, ".vst3") || endsWith(path, ".VST3")) {
            modules.push_back(path);
            return;
        }
        for (const auto& entry : std::filesystem::directory_iterator(path, ec)) {
            collectModules(entry.path().string(), modules);
        }
    } else if (endsWith(path, ".vst3") || endsWith(path, ".VST3") || endsWith(path, ".dll")) {
        modules.push_back(path);
    }
}

class Vst3HostedPlugin final : public HostedPlugin {
  public:
    Vst3HostedPlugin(PluginDescriptor descriptor, std::shared_ptr<Hosting::Module> module,
                     Hosting::ClassInfo classInfo)
        : descriptor_(std::move(descriptor)), module_(std::move(module)),
          classInfo_(std::move(classInfo)) {}

    ~Vst3HostedPlugin() override { release(); }

    const PluginDescriptor& descriptor() const noexcept override { return descriptor_; }

    bool prepare(double sampleRate, int maxBlockSize, int inputChannels, int outputChannels,
                 std::string* error) override {
        release();
        if (!module_) return fail(error, "no VST3 module");
        if (maxBlockSize <= 0) return fail(error, "invalid block size");

        provider_ = std::make_unique<Steinberg::Vst::PlugProvider>(module_->getFactory(),
                                                                  classInfo_);
        if (!provider_->initialize()) {
            provider_.reset();
            return fail(error, "cannot initialize the VST3 plugin provider");
        }
        component_ = provider_->getComponentPtr();
        controller_ = provider_->getControllerPtr();
        if (!component_) {
            release();
            return fail(error, "VST3 plugin has no component");
        }

        component_->initialize(hostApplication());
        if (controller_) controller_->initialize(hostApplication());

        processor_ = Steinberg::U::cast<Steinberg::Vst::IAudioProcessor>(component_);
        if (!processor_) {
            release();
            return fail(error, "VST3 plugin has no audio processor");
        }

        maxBlockSize_ = maxBlockSize;
        sampleRate_ = sampleRate;

        Steinberg::Vst::ProcessSetup setup{};
        setup.processMode = Steinberg::Vst::kRealtime;
        setup.symbolicSampleSize = Steinberg::Vst::kSample32;
        setup.sampleRate = sampleRate;
        setup.maxSamplesPerBlock = maxBlockSize;
        if (processor_->setupProcessing(setup) != kResultOk) {
            release();
            return fail(error, "setupProcessing failed");
        }

        // Activate only the main audio buses; extras stay inactive for now.
        for (const auto direction : {Steinberg::Vst::kInput, Steinberg::Vst::kOutput}) {
            const int32 busCount = component_->getBusCount(Steinberg::Vst::kAudio, direction);
            for (int32 bus = 0; bus < busCount; ++bus) {
                Steinberg::Vst::BusInfo info{};
                if (component_->getBusInfo(Steinberg::Vst::kAudio, direction, bus, info) !=
                    kResultOk) {
                    continue;
                }
                const bool active = bus == 0 && info.busType == Steinberg::Vst::kMain;
                component_->activateBus(Steinberg::Vst::kAudio, direction, bus, active);
            }
        }

        if (component_->setActive(true) != kResultOk) {
            release();
            return fail(error, "setActive failed");
        }
        // setProcessing is optional: the SDK's AudioEffect returns
        // kNotImplemented, which is not a failure.
        processor_->setProcessing(true);

        // No owned buffers: the host points the buses at the app's audio block
        // on every process call (setChannelBuffers).
        if (!processData_.prepare(*component_, 0, Steinberg::Vst::kSample32)) {
            release();
            return fail(error, "cannot prepare process data");
        }

        zeroBuffer_.assign(static_cast<std::size_t>(maxBlockSize), 0.0f);
        channelScratch_.assign(64, nullptr);
        eventList_.setMaxSize(1024);
        prepared_ = true;
        (void)inputChannels;
        (void)outputChannels;
        return true;
    }

    void release() override {
        if (processor_) processor_->setProcessing(false);
        if (component_) component_->setActive(false);
        processData_.unprepare();
        if (component_) component_->terminate();
        if (controller_) controller_->terminate();
        processor_ = nullptr;
        controller_ = nullptr;
        component_ = nullptr;
        provider_.reset();
        prepared_ = false;
    }

    void process(const ProcessContext& context, AudioBlock& audio,
                 std::span<const Event> events) noexcept override {
        if (!prepared_ || !processor_) return;
        const int frames = std::min(audio.numFrames, maxBlockSize_);
        if (frames <= 0) return;

        Steinberg::Vst::ProcessContext vstContext{};
        vstContext.sampleRate = context.sampleRate > 0.0 ? context.sampleRate : sampleRate_;
        vstContext.projectTimeSamples = context.samplePosition;
        vstContext.continousTimeSamples = context.samplePosition;
        vstContext.tempo = context.transport.bpm;
        vstContext.timeSigNumerator = context.transport.timeSigNumerator;
        vstContext.timeSigDenominator = context.transport.timeSigDenominator;
        vstContext.state = context.transport.playing ? Steinberg::Vst::ProcessContext::kPlaying
                                                     : 0;

        eventList_.clear();
        for (const Event& source : events) {
            Steinberg::Vst::Event event{};
            event.busIndex = 0;
            event.sampleOffset = std::clamp(source.sampleOffset, 0, frames - 1);
            if (source.type == EventType::NoteOn) {
                event.type = Steinberg::Vst::Event::kNoteOnEvent;
                event.noteOn.channel = 0;
                event.noteOn.pitch = source.note;
                event.noteOn.velocity = source.value;
                event.noteOn.noteId = -1;
            } else if (source.type == EventType::NoteOff) {
                event.type = Steinberg::Vst::Event::kNoteOffEvent;
                event.noteOff.channel = 0;
                event.noteOff.pitch = source.note;
                event.noteOff.noteId = -1;
            } else if (source.type == EventType::Midi) {
                const std::uint8_t status = source.midi[0] & 0xF0;
                if (status == 0x90) {
                    event.type = Steinberg::Vst::Event::kNoteOnEvent;
                    event.noteOn.channel = source.midi[0] & 0x0F;
                    event.noteOn.pitch = source.midi[1];
                    event.noteOn.velocity = static_cast<float>(source.midi[2]) / 127.0f;
                    event.noteOn.noteId = -1;
                } else if (status == 0x80) {
                    event.type = Steinberg::Vst::Event::kNoteOffEvent;
                    event.noteOff.channel = source.midi[0] & 0x0F;
                    event.noteOff.pitch = source.midi[1];
                    event.noteOff.velocity = static_cast<float>(source.midi[2]) / 127.0f;
                    event.noteOff.noteId = -1;
                } else {
                    continue;
                }
            } else {
                continue;
            }
            eventList_.addEvent(event);
        }

        inputParameterChanges_.clearQueue();
        {
            ParamChange change;
            while (paramQueue_.pop(change)) {
                Steinberg::int32 index = 0;
                Steinberg::Vst::IParamValueQueue* queue =
                    inputParameterChanges_.addParameterData(change.id, index);
                if (queue != nullptr) {
                    Steinberg::int32 point = 0;
                    queue->addPoint(0, change.value, point);
                }
            }
        }

        processData_.processContext = &vstContext;
        processData_.numSamples = frames;
        processData_.inputEvents = &eventList_;
        processData_.outputEvents = &outputEventList_;
        processData_.inputParameterChanges = &inputParameterChanges_;
        processData_.outputParameterChanges = &outputParameterChanges_;

        auto mapBus = [&](bool output, int busIndex) {
            auto& bus = output ? processData_.outputs[busIndex] : processData_.inputs[busIndex];
            const int count = std::min<int>(bus.numChannels,
                                           static_cast<int>(channelScratch_.size()));
            for (int channel = 0; channel < count; ++channel) {
                channelScratch_[static_cast<std::size_t>(channel)] =
                    (busIndex == 0 && channel < audio.numChannels)
                        ? audio.channels[channel]
                        : zeroBuffer_.data();
            }
            processData_.setChannelBuffers(
                output ? Steinberg::Vst::kOutput : Steinberg::Vst::kInput, busIndex,
                channelScratch_.data(), count);
            if (!output) {
                bus.silenceFlags = (busIndex == 0) ? 0
                                                   : Steinberg::Vst::HostProcessData::kAllChannelsSilent;
            } else {
                bus.silenceFlags = 0;
            }
        };
        for (int bus = 0; bus < processData_.numInputs; ++bus) mapBus(false, bus);
        for (int bus = 0; bus < processData_.numOutputs; ++bus) mapBus(true, bus);

        processor_->process(processData_);

        outputEventList_.clear();
        outputParameterChanges_.clearQueue();
    }

    bool saveState(std::vector<std::uint8_t>* state, std::string* error) const override {
        if (!component_) return fail(error, "no VST3 plugin loaded");
        MemoryStream componentStream;
        if (component_->getState(&componentStream) != kResultOk) {
            return fail(error, "cannot save the VST3 component state");
        }
        MemoryStream controllerStream;
        // Single-component plugins implement IEditController on the component
        // and return kNotImplemented here; that is not a failure.
        if (controller_) {
            const Steinberg::tresult result = controller_->getState(&controllerStream);
            if (result != kResultOk && result != Steinberg::kNotImplemented) {
                return fail(error, "cannot save the VST3 controller state");
            }
        }
        const auto componentSize = static_cast<std::uint32_t>(componentStream.getSize());
        const auto controllerSize = static_cast<std::uint32_t>(controllerStream.getSize());
        constexpr std::uint32_t kMagic = 0x534B504F; // "OPKS"
        constexpr std::uint32_t kVersion = 1;
        state->assign(16 + componentSize + controllerSize, 0);
        std::memcpy(state->data(), &kMagic, 4);
        std::memcpy(state->data() + 4, &kVersion, 4);
        std::memcpy(state->data() + 8, &componentSize, 4);
        std::memcpy(state->data() + 12, &controllerSize, 4);
        if (componentSize > 0) {
            std::memcpy(state->data() + 16, componentStream.getData(), componentSize);
        }
        if (controllerSize > 0) {
            std::memcpy(state->data() + 16 + componentSize, controllerStream.getData(),
                        controllerSize);
        }
        return true;
    }

    bool loadState(std::span<const std::uint8_t> state, std::string* error) override {
        if (!component_) return fail(error, "no VST3 plugin loaded");
        if (state.size() < 16) return fail(error, "state chunk too short");
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t componentSize = 0;
        std::uint32_t controllerSize = 0;
        std::memcpy(&magic, state.data(), 4);
        std::memcpy(&version, state.data() + 4, 4);
        std::memcpy(&componentSize, state.data() + 8, 4);
        std::memcpy(&controllerSize, state.data() + 12, 4);
        constexpr std::uint32_t kMagic = 0x534B504F;
        if (magic != kMagic || version != 1) return fail(error, "unknown state chunk");
        if (state.size() < 16ull + componentSize + controllerSize) {
            return fail(error, "truncated state chunk");
        }
        if (componentSize > 0) {
            MemoryStream stream(const_cast<std::uint8_t*>(state.data() + 16), componentSize);
            if (component_->setState(&stream) != kResultOk) {
                return fail(error, "cannot restore the VST3 component state");
            }
        }
        if (controller_ && controllerSize > 0) {
            MemoryStream stream(const_cast<std::uint8_t*>(state.data() + 16 + componentSize),
                                controllerSize);
            if (controller_->setState(&stream) != kResultOk) {
                return fail(error, "cannot restore the VST3 controller state");
            }
        }
        return true;
    }

    int parameterCount() const override {
        return controller_ ? controller_->getParameterCount() : 0;
    }

    bool parameterInfo(int index, ParameterInfo* info) const override {
        if (!controller_ || info == nullptr) return false;
        Steinberg::Vst::ParameterInfo vstInfo{};
        if (controller_->getParameterInfo(index, vstInfo) != kResultOk) return false;
        std::u16string utf16;
        for (int i = 0; i < 128 && vstInfo.title[i] != 0; ++i) {
            utf16.push_back(static_cast<char16_t>(vstInfo.title[i]));
        }
        info->id = vstInfo.id;
        info->title = Steinberg::StringConvert::convert(utf16);
        std::u16string units16;
        for (int i = 0; i < 128 && vstInfo.units[i] != 0; ++i) {
            units16.push_back(static_cast<char16_t>(vstInfo.units[i]));
        }
        info->units = Steinberg::StringConvert::convert(units16);
        info->defaultNormalized = vstInfo.defaultNormalizedValue;
        info->stepCount = vstInfo.stepCount;
        info->isBypass = (vstInfo.flags & Steinberg::Vst::ParameterInfo::kIsBypass) != 0;
        return true;
    }

    bool setParameter(std::uint32_t id, double normalized) override {
        ParamChange change;
        change.id = id;
        change.value = static_cast<float>(std::clamp(normalized, 0.0, 1.0));
        return paramQueue_.push(change);
    }

    double getParameter(std::uint32_t id) const override {
        return controller_ ? controller_->getParamNormalized(id) : 0.0;
    }

    int latencySamples() const override {
        return processor_ ? processor_->getLatencySamples() : 0;
    }

  private:
    struct ParamChange {
        std::uint32_t id { 0 };
        float value { 0.0f };
    };

    PluginDescriptor descriptor_;
    std::shared_ptr<Hosting::Module> module_;
    Hosting::ClassInfo classInfo_;
    std::unique_ptr<Steinberg::Vst::PlugProvider> provider_;
    IPtr<Steinberg::Vst::IComponent> component_;
    IPtr<Steinberg::Vst::IAudioProcessor> processor_;
    IPtr<Steinberg::Vst::IEditController> controller_;
    Steinberg::Vst::HostProcessData processData_;
    Steinberg::Vst::EventList eventList_;
    Steinberg::Vst::EventList outputEventList_;
    Steinberg::Vst::ParameterChanges inputParameterChanges_;
    Steinberg::Vst::ParameterChanges outputParameterChanges_;
    std::vector<float> zeroBuffer_;
    std::vector<float*> channelScratch_;
    opk::SpscQueue<ParamChange, 512> paramQueue_;
    int maxBlockSize_ = 0;
    double sampleRate_ = 0.0;
    bool prepared_ = false;
};

class Vst3PluginHost final : public PluginHost {
  public:
    PluginScanResult scan(const std::vector<std::string>& modulePaths) override {
        PluginScanResult result;
        for (const std::string& path : modulePaths) {
            std::vector<std::string> modules;
            collectModules(path, modules);
            for (const std::string& modulePath : modules) {
                std::string error;
                auto module = Hosting::Module::create(modulePath, error);
                if (!module) {
                    result.failedModules.push_back(modulePath + (error.empty() ? "" : ": " + error));
                    continue;
                }
                for (const auto& classInfo : module->getFactory().classInfos()) {
                    if (classInfo.category() != kVstAudioEffectClass) continue;
                    PluginDescriptor descriptor;
                    descriptor.format = PluginFormat::Vst3;
                    descriptor.modulePath = modulePath;
                    descriptor.classId = classInfo.ID().toString();
                    descriptor.name = classInfo.name();
                    descriptor.manufacturer = classInfo.vendor();
                    descriptor.version = classInfo.version();
                    const auto& subCategories = classInfo.subCategories();
                    descriptor.isInstrument =
                        std::find(subCategories.begin(), subCategories.end(), "Instrument") !=
                        subCategories.end();
                    result.plugins.push_back(std::move(descriptor));
                }
            }
        }
        return result;
    }

    std::unique_ptr<HostedPlugin> create(const PluginDescriptor& descriptor,
                                         std::string* error) override {
        if (descriptor.format != PluginFormat::Vst3) {
            fail(error, "unsupported plugin format");
            return nullptr;
        }
        std::string moduleError;
        auto module = Hosting::Module::create(descriptor.modulePath, moduleError);
        if (!module) {
            fail(error, "cannot load " + descriptor.modulePath + ": " + moduleError);
            return nullptr;
        }
        for (const auto& classInfo : module->getFactory().classInfos()) {
            if (classInfo.ID().toString() == descriptor.classId) {
                return std::make_unique<Vst3HostedPlugin>(descriptor, std::move(module),
                                                          classInfo);
            }
        }
        fail(error, "class id not found in " + descriptor.modulePath);
        return nullptr;
    }
};

} // namespace

std::unique_ptr<PluginHost> createPluginHost() {
    return std::make_unique<Vst3PluginHost>();
}

} // namespace opk::app
