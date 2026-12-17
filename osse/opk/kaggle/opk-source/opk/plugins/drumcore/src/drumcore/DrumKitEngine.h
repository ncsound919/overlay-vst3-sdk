#pragma once

// DrumCore realtime player, JUCE-free.
//
// The original processor (DrumCore/source/plugin/PluginProcessor.cpp) is a
// thin realtime layer around the offline renderer: a factory preset is
// pre-rendered at three velocity layers on the message thread and played back
// from a fixed slot pool. Rendering, slot allocation, the hat choke and the
// drum bus are ported here algorithm-for-algorithm. Each preset bank is
// rendered once on the message thread and then read-only on the audio thread,
// so a preset change is a lock-free index swap.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "drum/dsp.h"
#include "drum/presets.h"
#include "drum/spec.h"
#include "drum/voices.h"

namespace drumcore {

class DrumKit {
  public:
    static constexpr int kNumVoices = drum::kNumVoices;
    static constexpr int kNumLayers = 3;
    static constexpr int kNumSlots = 48;
    static constexpr int kMaxPresets = 32;
    static constexpr double kLayerVelocity[kNumLayers] = {0.35, 0.7, 1.0};

    static int voiceForNote(int note) noexcept {
        static constexpr int kNotes[kNumVoices] = {36, 38, 39, 42, 46, 45};
        for (int i = 0; i < kNumVoices; ++i) {
            if (kNotes[i] == note) return i;
        }
        return -1;
    }

    static int noteForVoice(int voice) noexcept {
        static constexpr int kNotes[kNumVoices] = {36, 38, 39, 42, 46, 45};
        if (voice < 0) voice = 0;
        if (voice >= kNumVoices) voice = kNumVoices - 1;
        return kNotes[voice];
    }

    static int numPresets() noexcept {
        return static_cast<int>(drum::factoryPresets().size());
    }

    // Message thread, audio suspended: forgets every rendered bank.
    void prepare(double sampleRate) {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        dcL_.set(sampleRate_);
        dcR_.set(sampleRate_);
        playingPreset_ = -1;
        activeSlots_ = 0;
        for (Slot& slot : slots_) slot = Slot{};
        for (auto& ready : ready_) ready.store(false, std::memory_order_release);
        prepared_ = true;
    }

    // Message thread, audio suspended.
    void reset() noexcept {
        allNotesOff();
        dcL_.reset();
        dcR_.reset();
        activeSlots_ = 0;
    }

    // Any thread: only this atomic changes; the audio thread swaps when the
    // requested bank is rendered.
    void selectPreset(int index) noexcept {
        if (index < 0) index = 0;
        if (index >= kMaxPresets) index = kMaxPresets - 1;
        selectedPreset_.store(index, std::memory_order_release);
    }

    // Message thread. Renders the bank if it is not ready yet; the audio
    // thread never reads a bank before this publishes it. Returns false when
    // the index is out of range or the engine is not prepared.
    bool ensurePresetRendered(int index) {
        if (!prepared_ || index < 0 || index >= numPresets()) return false;
        if (ready_[static_cast<std::size_t>(index)].load(std::memory_order_acquire)) return true;
        renderBank(banks_[static_cast<std::size_t>(index)],
                   drum::factoryPresets()[static_cast<std::size_t>(index)]);
        ready_[static_cast<std::size_t>(index)].store(true, std::memory_order_release);
        return true;
    }

    int selectedPreset() const noexcept {
        return selectedPreset_.load(std::memory_order_acquire);
    }

    int playingPreset() const noexcept { return playingPreset_; }

    // Audio thread, first thing in the block.
    void beginBlock() noexcept {
        const int wanted = selectedPreset();
        if (wanted == playingPreset_) return;
        if (wanted < 0 || wanted >= kMaxPresets) return;
        if (!ready_[static_cast<std::size_t>(wanted)].load(std::memory_order_acquire)) return;
        playingPreset_ = wanted;
        allNotesOff();
    }

    void noteOn(int voice, float velocity, float levelDb) noexcept {
        if (voice < 0 || voice >= kNumVoices) return;
        if (velocity <= 0.0f) return;
        if (playingPreset_ < 0) return;

        const Bank& bank = banks_[static_cast<std::size_t>(playingPreset_)];
        if (!bank.patch.has_voice(static_cast<drum::VoiceId>(voice))) return;

        // The pattern engine chokes open hats on the next hat or open hat,
        // with a short fade so the choke does not click.
        if (voice == static_cast<int>(drum::VoiceId::Hat) ||
            voice == static_cast<int>(drum::VoiceId::HatOpen)) {
            const float step = 1.0f / static_cast<float>(std::max(1.0, 0.004 * sampleRate_));
            for (Slot& slot : slots_) {
                if (slot.voice == static_cast<int>(drum::VoiceId::HatOpen) && slot.active &&
                    !slot.fading) {
                    slot.fading = true;
                    slot.fadeStep = step;
                }
            }
        }

        int layer = 0;
        double best = 1.0e9;
        for (int i = 0; i < kNumLayers; ++i) {
            const double diff = std::fabs(static_cast<double>(velocity) - kLayerVelocity[i]);
            if (diff < best) {
                best = diff;
                layer = i;
            }
        }

        int slotIndex = -1;
        for (int i = 0; i < kNumSlots; ++i) {
            if (!slots_[static_cast<std::size_t>(i)].active) {
                slotIndex = i;
                break;
            }
        }
        if (slotIndex < 0) {
            slotIndex = 0;
            for (int i = 1; i < kNumSlots; ++i) {
                if (slots_[static_cast<std::size_t>(i)].order <
                    slots_[static_cast<std::size_t>(slotIndex)].order) {
                    slotIndex = i;
                }
            }
        }

        const double velocityGain =
            std::pow(static_cast<double>(std::clamp(velocity, 0.01f, 1.0f)), 1.2);
        const double gain =
            drum::gain_db(drum::voiceGainDb(bank.patch, static_cast<drum::VoiceId>(voice)) +
                          static_cast<double>(levelDb)) *
            velocityGain;
        double left = 0.7071;
        double right = 0.7071;
        drum::panGains(drum::voicePan(bank.patch, static_cast<drum::VoiceId>(voice)), &left,
                       &right);

        Slot& slot = slots_[static_cast<std::size_t>(slotIndex)];
        slot = Slot{};
        slot.active = true;
        slot.bank = playingPreset_;
        slot.voice = voice;
        slot.layer = layer;
        slot.pos = 0;
        slot.gainL = static_cast<float>(gain * left);
        slot.gainR = static_cast<float>(gain * right);
        slot.order = ++order_;
    }

    void allNotesOff() noexcept {
        for (Slot& slot : slots_) slot.active = false;
        activeSlots_ = 0;
    }

    int activeSlotsForVoice(int voice) const noexcept {
        int count = 0;
        for (const Slot& slot : slots_) {
            if (slot.active && slot.voice == voice) ++count;
        }
        return count;
    }

    // Adds the active slots into left/right. start/count are absolute frame
    // positions inside the host block (the buffers point at frame 0).
    void render(float* left, float* right, int start, int count) noexcept {
        if (left == nullptr || count <= 0) return;
        const int active = playingPreset_;

        for (int i = 0; i < count; ++i) {
            for (Slot& slot : slots_) {
                if (!slot.active) continue;
                if (slot.bank != active) {
                    slot.active = false;
                    continue;
                }
                if (slot.fading && slot.fade <= 0.0f) {
                    slot.active = false;
                    continue;
                }
                const std::vector<float>& samples =
                    banks_[static_cast<std::size_t>(slot.bank)]
                        .voices[static_cast<std::size_t>(slot.voice)]
                        .layers[static_cast<std::size_t>(slot.layer)];
                if (slot.pos >= samples.size()) {
                    slot.active = false;
                    continue;
                }
                const float value = samples[slot.pos++] * (slot.fading ? slot.fade : 1.0f);
                left[start + i] += value * slot.gainL;
                if (right != nullptr) right[start + i] += value * slot.gainR;
                if (slot.fading) {
                    slot.fade -= slot.fadeStep;
                    if (slot.fade <= 0.0f) slot.active = false;
                }
            }
        }

        int activeCount = 0;
        for (const Slot& slot : slots_) {
            if (slot.active) ++activeCount;
        }
        activeSlots_ = activeCount;
    }

    // The drum bus: glue saturation, DC blockers, output trim and the soft
    // clip ceiling, exactly as DrumCoreAudioProcessor::processBlock does it.
    void processBus(float* left, float* right, int count, float masterDb) noexcept {
        if (playingPreset_ < 0 || count <= 0) return;
        const drum::Patch& patch = banks_[static_cast<std::size_t>(playingPreset_)].patch;
        const double ceiling = drum::gain_db(patch.bus.ceiling_db);
        const double trim = drum::gain_db(patch.bus.level_db) * drum::gain_db(masterDb);

        for (int i = 0; i < count; ++i) {
            if (left != nullptr) {
                double value = static_cast<double>(left[i]);
                value = drum::saturate(value, patch.bus.drive);
                value = dcL_.process(value) * trim;
                left[i] = static_cast<float>(drum::softClip(value, ceiling));
            }
            if (right != nullptr) {
                double value = static_cast<double>(right[i]);
                value = drum::saturate(value, patch.bus.drive);
                value = dcR_.process(value) * trim;
                right[i] = static_cast<float>(drum::softClip(value, ceiling));
            }
        }
    }

    int activeSlotCount() const noexcept { return activeSlots_; }

    const drum::Patch& playingPatch() const noexcept {
        static const drum::Patch kEmpty{};
        if (playingPreset_ < 0) return kEmpty;
        return banks_[static_cast<std::size_t>(playingPreset_)].patch;
    }

    double sampleRate() const noexcept { return sampleRate_; }

  private:
    struct LayerSet {
        std::array<std::vector<float>, kNumLayers> layers;
    };
    struct Bank {
        drum::Patch patch;
        std::array<LayerSet, kNumVoices> voices;
    };
    struct Slot {
        int bank = -1;
        int voice = 0;
        int layer = 0;
        std::size_t pos = 0;
        float gainL = 0.0f;
        float gainR = 0.0f;
        float fade = 1.0f;
        float fadeStep = 0.0f;
        bool fading = false;
        bool active = false;
        std::uint64_t order = 0;
    };

    void renderBank(Bank& bank, const drum::Patch& patch) {
        bank.patch = patch;
        for (int voice = 0; voice < kNumVoices; ++voice) {
            for (int layer = 0; layer < kNumLayers; ++layer) {
                bank.voices[static_cast<std::size_t>(voice)]
                    .layers[static_cast<std::size_t>(layer)]
                    .clear();
            }
        }

        for (int voice = 0; voice < kNumVoices; ++voice) {
            if (!bank.patch.has_voice(static_cast<drum::VoiceId>(voice))) continue;
            for (int layer = 0; layer < kNumLayers; ++layer) {
                std::vector<double> mono =
                    drum::renderVoice(static_cast<drum::VoiceId>(voice), bank.patch,
                                      sampleRate_, kLayerVelocity[layer], 0);
                std::vector<float>& target =
                    bank.voices[static_cast<std::size_t>(voice)]
                        .layers[static_cast<std::size_t>(layer)];
                target.clear();
                target.reserve(mono.size());
                for (const double sample : mono) {
                    target.push_back(static_cast<float>(sample));
                }
            }
        }
    }

    std::array<Bank, kMaxPresets> banks_{};
    std::array<std::atomic<bool>, kMaxPresets> ready_{};
    bool prepared_ = false;
    std::atomic<int> selectedPreset_{0};
    int playingPreset_ = -1;

    std::array<Slot, kNumSlots> slots_{};
    std::uint64_t order_ = 0;
    int activeSlots_ = 0;

    double sampleRate_ = 48000.0;
    drum::DCBlocker dcL_;
    drum::DCBlocker dcR_;
};

} // namespace drumcore
