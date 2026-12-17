#pragma once

// Overlay Space: one split-screen plugin hosting the Overlay Reverb and
// Overlay Delay engines in series (reverb -> delay). Each engine keeps its
// own parameter registry inside its own translation unit; this shell exposes
// one combined parameter surface with `rv_` / `dl_` prefixed IDs and routes
// values to the matching engine.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <opk/plugin.h>
#include <opk/rt/ScopedNoDenormals.h>
#include <opk/rt/realtime.h>
#include <opk/scope.h>

#include "DelaySection.h"
#include "ReverbSection.h"
#include "opk_params.generated.h"

namespace opk::plugins {

class OverlaySpacePlugin final : public Plugin {
  public:
    static constexpr int kNumParams =
        static_cast<int>(opk::generated::kOverlaySpaceParams.size());

    OverlaySpacePlugin() noexcept {
        opk::generated::registerOverlaySpaceParams(params_);
        opk::generated::registerOverlaySpaceMeters(meters_);
        meterRvL_ = meters_.find("rv_out_l");
        meterRvR_ = meters_.find("rv_out_r");
        meterDlL_ = meters_.find("dl_out_l");
        meterDlR_ = meters_.find("dl_out_r");

        for (int i = 0; i < kNumParams; ++i)
            targets_[static_cast<std::size_t>(i)].store(params_.info(i).defaultValue,
                                                        std::memory_order_relaxed);
        lastPushed_.fill(std::numeric_limits<float>::quiet_NaN());
        buildRoutes();
    }

    const PluginInfo& info() const noexcept override {
        static const PluginInfo kInfo{opk::generated::kPluginName,
                                      opk::generated::kPluginVendor,
                                      opk::generated::kPluginVersion,
                                      opk::generated::kPluginUniqueId,
                                      false};
        return kInfo;
    }

    ParamRegistry& params() noexcept override { return params_; }
    MeterRegistry& meters() noexcept override { return meters_; }
    Scope* scope() noexcept override { return &scope_; }
    ResponseCurve* response() noexcept override { return reverb_.response(); }

    void prepare(const PrepareContext& context) override {
        sampleRate_ = context.sampleRate > 0.0 ? context.sampleRate : kDefaultSampleRate;
        reverb_.prepare(sampleRate_, context.maxBlockSize);
        delay_.prepare(sampleRate_, context.maxBlockSize);
        // Deliver deferred controls now that both engines are prepared (and
        // only when they differ, so a convolution default does not build its
        // IR twice).
        deliverDeferred();
        scope_.clear();
    }

    void reset() override {
        reverb_.reset();
        delay_.reset();
        scope_.clear();
    }

    int latencySamples() const override {
        return reverb_.latencySamples() + delay_.latencySamples();
    }

    OPK_NONBLOCKING void process(const ProcessContext& context, const AudioBlock& audio,
                                 std::span<const Event> events) noexcept override {
        const rt::ScopedNoDenormals noDenormals;
        if (!audio.valid()) return;

        for (const Event& event : events) {
            if (event.type == EventType::ParamValue && event.param >= 0 &&
                event.param < kNumParams) {
                targets_[static_cast<std::size_t>(event.param)].store(
                    params_.denormalise(event.param, event.value),
                    std::memory_order_relaxed);
            }
        }

        // Push changed values into the engines. The reverb's IR rebuild request
        // is lock-free in the pinned Overlay Space copy, so every parameter can
        // be delivered from the audio thread.
        for (int i = 0; i < kNumParams; ++i) {
            const auto slot = static_cast<std::size_t>(i);
            const float value = targets_[slot].load(std::memory_order_relaxed);
            if (value == lastPushed_[slot]) continue;
            lastPushed_[slot] = value;
            const Route& route = routes_[slot];
            if (route.index == kInvalidParam) continue;
            // Parameters whose engine setter does message-thread work (sync
            // bus attach, lazy IR build) are delivered by paramChanged.
            if (route.deferToMessageThread) continue;
            push(route, value);
        }

        const int channels = std::min(audio.numChannels, 2);
        float* left = audio.channels[0];
        float* right = channels > 1 ? audio.channels[1] : nullptr;
        const int frames = audio.numFrames;
        if (frames == 0) return;

        reverb_.process(context, left, right, frames);
        delay_.process(context, left, right, frames);

        for (int i = 0; i < frames; ++i) {
            const float l = left[i];
            const float r = right != nullptr ? right[i] : l;
            scope_.write(l, r);
        }

        meters_.setValue(meterRvL_, reverb_.meterValue("out.l"));
        meters_.setValue(meterRvR_, reverb_.meterValue("out.r"));
        meters_.setValue(meterDlL_, delay_.meterValue("out.l"));
        meters_.setValue(meterDlR_, delay_.meterValue("out.r"));
    }

    void paramChanged(ParamIndex index, float plainValue) noexcept override {
        if (index < 0 || index >= kNumParams) return;
        targets_[static_cast<std::size_t>(index)].store(plainValue,
                                                        std::memory_order_relaxed);
        const Route& route = routes_[static_cast<std::size_t>(index)];
        if (route.index != kInvalidParam) push(route, plainValue);

        // Flush controls that were deferred from the audio thread.
        deliverDeferred();
    }

    float paramValue(ParamIndex index) const noexcept override {
        if (index < 0 || index >= kNumParams) return 0.0f;
        return targets_[static_cast<std::size_t>(index)].load(std::memory_order_relaxed);
    }



    // ---------------------------------------------------------------- state --
    void saveState(StateWriter& writer) const override {
        writer.writeU32(static_cast<std::uint32_t>(kNumParams));
        for (int i = 0; i < kNumParams; ++i) {
            writer.writeU64(params_.stableId(i));
            writer.writeF32(params_.normalise(
                i, targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed)));
        }
        writeSectionState(writer, reverb_);
        writeSectionState(writer, delay_);
    }

    bool loadState(StateReader& reader) override {
        std::uint32_t count = 0;
        if (!reader.readU32(count)) return false;
        if (count > static_cast<std::uint32_t>(kNumParams)) return false;
        for (std::uint32_t n = 0; n < count; ++n) {
            std::uint64_t id = 0;
            float normalised = 0.0f;
            if (!reader.readU64(id) || !reader.readF32(normalised)) return false;
            const ParamIndex index = params_.find(id);
            if (index != kInvalidParam)
                targets_[static_cast<std::size_t>(index)].store(
                    params_.denormalise(index, normalised), std::memory_order_relaxed);
        }
        bool reverbLoaded = false;
        bool delayLoaded = false;
        if (!readSectionState(reader, reverb_, &reverbLoaded)) return false;
        if (!readSectionState(reader, delay_, &delayLoaded)) return false;

        // A loaded section is authoritative: resync its half of the combined
        // surface. A skipped section (size 0) must not clobber the values that
        // were just read from the combined parameter list.
        for (int i = 0; i < kNumParams; ++i) {
            const auto slot = static_cast<std::size_t>(i);
            const Route& route = routes_[slot];
            if (route.index == kInvalidParam) continue;
            const bool loaded = route.section == 0 ? reverbLoaded : delayLoaded;
            if (!loaded) continue;
            const float value = route.section == 0 ? reverb_.paramValue(route.index)
                                                   : delay_.paramValue(route.index);
            targets_[slot].store(value, std::memory_order_relaxed);
            lastPushed_[slot] = std::numeric_limits<float>::quiet_NaN();
        }
        return true;
    }

    std::string uiStateJson() override {
        const std::string rv = reverb_.uiStateJson();
        const std::string dl = delay_.uiStateJson();
        // Only splice payloads that really are JSON objects; otherwise hand
        // the engine's own string through untouched.
        const std::string rvBody = objectBody(rv);
        const std::string dlBody = objectBody(dl);
        if (rvBody.empty()) return dl;
        if (dlBody.empty()) return rv;
        return "{" + rvBody + "," + dlBody + "}";
    }

    std::string uiAction(std::string_view actionId, std::string_view payload) override {
        if (actionId.starts_with("rv_")) return reverb_.uiAction(actionId.substr(3), payload);
        if (actionId.starts_with("dl_")) return delay_.uiAction(actionId.substr(3), payload);
        // Legacy un-prefixed actions: the reverb owns the IR chooser, the delay
        // owns tap/half/double.
        std::string out = reverb_.uiAction(actionId, payload);
        if (out.empty()) out = delay_.uiAction(actionId, payload);
        return out;
    }

  private:
    struct Route {
        std::int8_t section = -1; // 0 reverb, 1 delay
        ParamIndex index = kInvalidParam;
        // True when the engine's setter is not safe on the audio thread.
        bool deferToMessageThread = false;
    };

    void buildRoutes() noexcept {
        for (int i = 0; i < kNumParams; ++i) {
            const auto slot = static_cast<std::size_t>(i);
            const std::string_view id = params_.info(i).id;
            Route& route = routes_[slot];
            if (id.starts_with("rv_")) {
                route.section = 0;
                route.index = reverb_.paramIndex(id.substr(3));
            } else if (id.starts_with("dl_")) {
                route.section = 1;
                route.index = delay_.paramIndex(id.substr(3));
                route.deferToMessageThread = id == "dl_sync_group";
            }
            if (id == "rv_algorithm") {
                // Selecting convolution builds the factory IR on first use.
                route.deferToMessageThread = true;
            }
        }
    }

    void push(const Route& route, float value) noexcept {
        if (route.section == 0) reverb_.setParamValue(route.index, value);
        else if (route.section == 1) delay_.setParamValue(route.index, value);
    }

    // Message thread: deliver deferred params whose engine value is stale.
    void deliverDeferred() noexcept {
        for (int i = 0; i < kNumParams; ++i) {
            const Route& route = routes_[static_cast<std::size_t>(i)];
            if (!route.deferToMessageThread || route.index == kInvalidParam) continue;
            const float value =
                targets_[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
            const float current = route.section == 0 ? reverb_.paramValue(route.index)
                                                     : delay_.paramValue(route.index);
            if (value != current) push(route, value);
        }
    }

    // Sections save into a generous heap buffer (state is message-thread only),
    // so a growing engine chunk is never silently truncated.
    static constexpr std::size_t kMaxSectionState = 1u << 20;

    template <typename Section>
    static void writeSectionState(StateWriter& writer, const Section& section) {
        std::vector<std::byte> buffer(kMaxSectionState);
        StateWriter sub{std::span<std::byte>(buffer)};
        section.saveState(sub);
        if (!sub.finalize() || !sub.ok()) {
            writer.writeU32(0); // unreadable section; loadState skips it
            return;
        }
        const auto size = static_cast<std::uint32_t>(sub.bytesWritten());
        writer.writeU32(size);
        writer.writeBytes(buffer.data(), size);
    }

    template <typename Section>
    static bool readSectionState(StateReader& reader, Section& section, bool* loaded) {
        if (loaded != nullptr) *loaded = false;
        std::uint32_t size = 0;
        if (!reader.readU32(size)) return false;
        if (size > kMaxSectionState) return false;
        if (size == 0) return true; // nothing was saved for this section
        std::vector<std::byte> buffer(size);
        if (!reader.readBytes(buffer.data(), size)) return false;
        StateReader sub(std::span<const std::byte>(buffer.data(), size));
        if (!sub.ok()) return false;
        const bool ok = section.loadState(sub);
        if (ok && loaded != nullptr) *loaded = true;
        return ok;
    }

    static std::string objectBody(const std::string& json) {
        const auto open = json.find('{');
        const auto close = json.rfind('}');
        if (open == std::string::npos || close == std::string::npos || close <= open)
            return {};
        return json.substr(open + 1, close - open - 1);
    }

    ParamRegistry params_;
    MeterRegistry meters_;
    MeterIndex meterRvL_ = kInvalidMeter;
    MeterIndex meterRvR_ = kInvalidMeter;
    MeterIndex meterDlL_ = kInvalidMeter;
    MeterIndex meterDlR_ = kInvalidMeter;
    Scope scope_;

    std::array<std::atomic<float>, kNumParams> targets_{};
    std::array<float, kNumParams> lastPushed_{};
    std::array<Route, kNumParams> routes_{};

    space::ReverbSection reverb_;
    space::DelaySection delay_;
    double sampleRate_ = kDefaultSampleRate;
};

} // namespace opk::plugins
