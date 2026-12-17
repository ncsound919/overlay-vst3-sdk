#pragma once

// VST3 hosting for the OPK MPC 3000 port.
//
// The JUCE plugin hosted third-party VST3 instruments and effects
// (VST3_HOSTING.md): one active instrument parallel to the engine and a serial
// effect chain after it. This is the OPK equivalent, built on the SDK's app
// host layer (opk::app::PluginHost, the same VST3 backend the standalone uses)
// instead of JUCE's hosting wrapper.
//
// Threading: scan / load / unload / prepare / saveState / loadState run on the
// message thread. The plugin's process() calls the audio-thread methods while
// holding its engine gate, and the UI actions that mutate the slots take the
// same gate, so the audio thread never observes a topology change.

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <opk/app/plugin_host.h>
#include <opk/events.h>
#include <opk/process.h>
#include <opk/state.h>

namespace mpc3000_opk {

class HostedVst3 {
  public:
    struct Slot {
        opk::app::PluginDescriptor descriptor;
        std::unique_ptr<opk::app::HostedPlugin> instance;
        bool bypassed = false;
        bool prepared = false;
        int latencySamples = 0;
    };

    HostedVst3() : host_(opk::app::createPluginHost()) {}
    ~HostedVst3() { releaseSlots(); }

    HostedVst3(const HostedVst3&) = delete;
    HostedVst3& operator=(const HostedVst3&) = delete;

    bool available() const noexcept { return host_ != nullptr; }

    // ---- message thread: discovery and topology -----------------------------
    bool scan(const std::vector<std::string>& modulePaths) {
        if (!host_) return false;
        scanResult_ = host_->scan(modulePaths);
        lastError_.clear();
        return true;
    }

    const std::vector<opk::app::PluginDescriptor>& scanned() const noexcept {
        return scanResult_.plugins;
    }

    // Loads one scanned plugin as an effect (appended to the serial chain).
    bool loadEffect(int scannedIndex, std::string* error) {
        const opk::app::PluginDescriptor* descriptor = scannedAt(scannedIndex);
        if (descriptor == nullptr) {
            lastError_ = "no scanned plugin at that index";
            if (error != nullptr) *error = lastError_;
            return false;
        }
        auto slot = makeSlot(*descriptor, error);
        if (!slot) return false;
        effects_.push_back(std::move(*slot));
        lastError_.clear();
        return true;
    }

    // Loads one scanned plugin as the hosted instrument (replaces any current one).
    bool loadInstrument(int scannedIndex, std::string* error) {
        const opk::app::PluginDescriptor* descriptor = scannedAt(scannedIndex);
        if (descriptor == nullptr) {
            lastError_ = "no scanned plugin at that index";
            if (error != nullptr) *error = lastError_;
            return false;
        }
        unloadInstrument();
        auto slot = makeSlot(*descriptor, error);
        if (!slot) return false;
        instrument_ = std::move(slot);
        lastError_.clear();
        return true;
    }

    void unloadEffect(int index) {
        if (index < 0 || index >= static_cast<int>(effects_.size())) return;
        releaseSlot(effects_[static_cast<std::size_t>(index)]);
        effects_.erase(effects_.begin() + index);
    }

    void unloadInstrument() {
        if (instrument_) releaseSlot(*instrument_);
        instrument_.reset();
    }

    bool bypassEffect(int index, bool bypassed) {
        if (index < 0 || index >= static_cast<int>(effects_.size())) return false;
        effects_[static_cast<std::size_t>(index)].bypassed = bypassed;
        return true;
    }

    void bypassInstrument(bool bypassed) {
        if (instrument_) instrument_->bypassed = bypassed;
    }

    bool hasInstrument() const noexcept { return instrument_ && instrument_->instance; }
    bool instrumentBypassed() const noexcept { return instrument_ && instrument_->bypassed; }
    bool hasEffects() const noexcept { return !effects_.empty(); }
    bool empty() const noexcept { return effects_.empty() && !hasInstrument(); }
    bool activeInstrument() const noexcept { return hasInstrument() && !instrument_->bypassed; }

    const std::string& lastError() const noexcept { return lastError_; }

    // ---- message thread: audio lifecycle ------------------------------------
    bool prepare(double sampleRate, int maxBlockSize, int numChannels, std::string* error) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        maxBlockSize_ = std::max(1, maxBlockSize);
        numChannels_ = std::max(1, numChannels);
        prepared_ = true;
        bool ok = true;
        for (Slot& slot : effects_)
            ok = prepareSlot(slot, error) && ok;
        if (instrument_)
            ok = prepareSlot(*instrument_, error) && ok;
        return ok;
    }

    void reset() noexcept {
        for (Slot& slot : effects_)
            if (slot.instance && slot.prepared) slot.instance->release();
        if (instrument_ && instrument_->instance && instrument_->prepared)
            instrument_->instance->release();
    }

    // ---- audio thread: processing -------------------------------------------
    void processEffects(const opk::ProcessContext& context, opk::AudioBlock& audio,
                        std::span<const opk::Event> events) noexcept {
        for (Slot& slot : effects_) {
            if (!slot.prepared || !slot.instance || slot.bypassed) continue;
            slot.instance->process(context, audio, events);
        }
    }

    void processInstrument(const opk::ProcessContext& context, opk::AudioBlock& audio,
                           std::span<const opk::Event> events) noexcept {
        if (!activeInstrument() || !instrument_->prepared) return;
        instrument_->instance->process(context, audio, events);
    }

    int effectLatencySamples() const noexcept {
        int total = 0;
        for (const Slot& slot : effects_)
            if (!slot.bypassed) total += slot.latencySamples;
        return total;
    }

    int instrumentLatencySamples() const noexcept {
        if (!activeInstrument()) return 0;
        return instrument_->latencySamples;
    }

    // ---- message thread: state ----------------------------------------------
    // Trailing state section (absent in payloads written before hosting):
    //   u32 effectCount | effectCount x slot |
    //   u8 hasInstrument | optional instrument slot
    // slot: string modulePath | string classId | string name | u8 bypassed |
    //       u32 stateLength | stateLength bytes
    void writeState(opk::StateWriter& writer) const {
        writer.writeU32(static_cast<std::uint32_t>(effects_.size()));
        for (const Slot& slot : effects_) writeSlot(writer, slot);
        writer.writeU8(instrument_ ? 1 : 0);
        if (instrument_) writeSlot(writer, *instrument_);
    }

    bool readState(opk::StateReader& reader) {
        lastError_.clear();
        releaseSlots();
        std::uint32_t effectCount = 0;
        std::uint8_t hasInstrument = 0;
        if (!reader.readU32(effectCount) || effectCount > 64) return false;
        for (std::uint32_t n = 0; n < effectCount; ++n) {
            Slot slot;
            if (!readSlot(reader, slot, false)) return false;
            effects_.push_back(std::move(slot));
        }
        if (!reader.readU8(hasInstrument)) return false;
        if (hasInstrument != 0) {
            auto slot = std::make_unique<Slot>();
            if (!readSlot(reader, *slot, true)) return false;
            instrument_ = std::move(slot);
        }
        if (prepared_) {
            std::string error;
            for (Slot& slot : effects_) prepareSlot(slot, &error);
            if (instrument_) prepareSlot(*instrument_, &error);
        }
        return true;
    }

    void clear() noexcept {
        releaseSlots();
        lastError_.clear();
    }

    struct LoadedInfo {
        std::string name;
        std::string modulePath;
        bool bypassed = false;
        int latencySamples = 0;
    };

    std::vector<LoadedInfo> effectInfos() const {
        std::vector<LoadedInfo> out;
        for (const Slot& slot : effects_) {
            out.push_back({slot.descriptor.name, slot.descriptor.modulePath,
                           slot.bypassed, slot.latencySamples});
        }
        return out;
    }

    bool instrumentInfo(LoadedInfo* out) const {
        if (!hasInstrument()) return false;
        if (out != nullptr) {
            *out = {instrument_->descriptor.name, instrument_->descriptor.modulePath,
                    instrument_->bypassed, instrument_->latencySamples};
        }
        return true;
    }

  private:
    const opk::app::PluginDescriptor* scannedAt(int index) const {
        if (index < 0 || index >= static_cast<int>(scanResult_.plugins.size())) return nullptr;
        return &scanResult_.plugins[static_cast<std::size_t>(index)];
    }

    void releaseSlot(Slot& slot) {
        if (slot.instance) {
            slot.instance->release();
            slot.instance.reset();
        }
        slot.prepared = false;
        slot.latencySamples = 0;
    }

    void releaseSlots() {
        for (Slot& slot : effects_) releaseSlot(slot);
        effects_.clear();
        if (instrument_) {
            releaseSlot(*instrument_);
            instrument_.reset();
        }
        prepared_ = false;
    }

    bool prepareSlot(Slot& slot, std::string* error) {
        if (!slot.instance) return false;
        slot.prepared = false;
        std::string slotError;
        if (!slot.instance->prepare(sampleRate_, maxBlockSize_, numChannels_, numChannels_,
                                    &slotError)) {
            if (error != nullptr) *error = slot.descriptor.name + ": " + slotError;
            lastError_ = (error != nullptr && !error->empty()) ? *error : slotError;
            return false;
        }
        slot.latencySamples = std::max(0, slot.instance->latencySamples());
        slot.prepared = true;
        return true;
    }

    std::unique_ptr<Slot> makeSlot(const opk::app::PluginDescriptor& descriptor,
                                   std::string* error) {
        if (!host_) {
            if (error != nullptr) *error = "VST3 host backend is not available";
            return nullptr;
        }
        auto slot = std::make_unique<Slot>();
        slot->descriptor = descriptor;
        std::string createError;
        slot->instance = host_->create(descriptor, &createError);
        if (!slot->instance) {
            if (error != nullptr) *error = createError.empty() ? "cannot create plugin" : createError;
            lastError_ = error != nullptr ? *error : "";
            return nullptr;
        }
        if (prepared_) {
            std::string prepError;
            if (!prepareSlot(*slot, &prepError)) {
                if (error != nullptr) *error = prepError;
                slot->instance.reset();
                return nullptr;
            }
        }
        return slot;
    }

    static void writeSlot(opk::StateWriter& writer, const Slot& slot) {
        writer.writeString(slot.descriptor.modulePath);
        writer.writeString(slot.descriptor.classId);
        writer.writeString(slot.descriptor.name);
        writer.writeU8(slot.bypassed ? 1 : 0);
        std::vector<std::uint8_t> state;
        std::string error;
        if (slot.instance && slot.instance->saveState(&state, &error)) {
            writer.writeU32(static_cast<std::uint32_t>(state.size()));
            if (!state.empty()) writer.writeBytes(state.data(), state.size());
        } else {
            writer.writeU32(0);
        }
    }

    bool readSlot(opk::StateReader& reader, Slot& slot, bool isInstrument) {
        std::string_view modulePath;
        std::string_view classId;
        std::string_view name;
        std::uint8_t bypassed = 0;
        std::uint32_t stateLength = 0;
        if (!reader.readString(modulePath) || !reader.readString(classId) ||
            !reader.readString(name) || !reader.readU8(bypassed) ||
            !reader.readU32(stateLength) || stateLength > (64u << 20)) {
            return false;
        }
        std::vector<std::uint8_t> state(stateLength);
        if (stateLength > 0 && !reader.readBytes(state.data(), stateLength)) return false;

        opk::app::PluginDescriptor descriptor;
        descriptor.format = opk::app::PluginFormat::Vst3;
        descriptor.modulePath = std::string(modulePath);
        descriptor.classId = std::string(classId);
        descriptor.name = std::string(name);
        descriptor.isInstrument = isInstrument;
        slot.descriptor = descriptor;
        slot.bypassed = bypassed != 0;

        if (!host_ || descriptor.modulePath.empty() || descriptor.classId.empty()) {
            lastError_ = "hosted plugin state could not be restored";
            return true; // keep reading: the rest of the state is still valid
        }
        std::string error;
        slot.instance = host_->create(descriptor, &error);
        if (!slot.instance) {
            // Missing or unloadable hosted plugin: keep the slot metadata so
            // the UI can report it; the rest of the state still loads.
            lastError_ = error.empty() ? ("missing hosted plugin: " + descriptor.name) : error;
            return true;
        }
        if (stateLength > 0) {
            std::string loadError;
            if (!slot.instance->loadState(state, &loadError)) {
                lastError_ = loadError.empty() ? "hosted plugin state rejected" : loadError;
            }
        }
        return true;
    }

    std::unique_ptr<opk::app::PluginHost> host_;
    opk::app::PluginScanResult scanResult_;
    std::vector<Slot> effects_;
    std::unique_ptr<Slot> instrument_;
    std::string lastError_;
    double sampleRate_ = 48000.0;
    int maxBlockSize_ = 0;
    int numChannels_ = 2;
    bool prepared_ = false;
};

} // namespace mpc3000_opk
