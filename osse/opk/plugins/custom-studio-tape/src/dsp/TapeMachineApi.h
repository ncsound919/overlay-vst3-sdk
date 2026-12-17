#pragma once

// JUCE-free port of Custom-Studio-Tape/native/Source/TapeMachine/
// TapeMachineApi.h. juce::var is replaced by nlohmann::json and the
// telemetry "probe" by a small fixed-capacity Probe value.

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "Compat.h"

namespace tape
{
    /* Continuous machine controls that can change at automation rate.

       They live outside the JSON snapshot the chain is built from so a slider
       move no longer rebuilds every component. The plugin owns one instance
       for its lifetime and hands the pointer to every component; test code
       leaves it null and the components keep the values they were constructed
       with. */
    struct RuntimeGlobals
    {
        std::atomic<float> bias { 0.0f };
        std::atomic<float> drive { 0.65f };
        std::atomic<float> headroom { 0.7f };
        std::atomic<float> wowFlutter { 0.3f };
        std::atomic<float> noise { 0.4f };
        std::atomic<float> crosstalk { 0.2f };
        std::atomic<float> printThrough { 0.15f };
        std::atomic<float> inputGainDb { 0.0f };

        // Summing/master section, read only by makeSummingMaster().
        std::atomic<float> glue { 0.35f };
        std::atomic<float> thd { 0.2f };
        std::atomic<float> analog { 0.4f };
        std::atomic<float> sumTracks { 8.0f };
        std::atomic<float> sumTrimDb { 0.0f };
        std::atomic<int> thdFlavour { 0 };
        mutable std::atomic<float> glueGrDb { 0.0f };
        mutable std::atomic<float> thdPct { 0.0f };
        mutable std::atomic<float> analogDrive { 0.0f };
    };

    /* Slot diagnostics. Every slot that modulates or filters time exposes its
       live state under a "probe" object; tests read only that plus the audio
       path. Cosmetics (knobSet) return nullopt. */
    struct Probe
    {
        struct Entry
        {
            std::string_view key;
            double value;
        };

        static constexpr int kCapacity = 12;
        std::array<Entry, kCapacity> entries {};
        int count = 0;

        void set (std::string_view key, double value)
        {
            if (count < kCapacity)
                entries[static_cast<std::size_t> (count++)] = { key, value };
        }

        double get (std::string_view key) const
        {
            for (int i = 0; i < count; ++i)
                if (entries[static_cast<std::size_t> (i)].key == key)
                    return entries[static_cast<std::size_t> (i)].value;

            return 0.0;
        }

        bool has (std::string_view key) const
        {
            for (int i = 0; i < count; ++i)
                if (entries[static_cast<std::size_t> (i)].key == key)
                    return true;

            return false;
        }
    };

    struct ComponentSpec
    {
        std::string slot;      // one of tape::slots
        std::string id;        // registry id, e.g. "mtc-456"
        nlohmann::json params; // merged family + component schema params

        double getD (std::string_view key, double fallback = 0.0) const;
        int getI (std::string_view key, int fallback = 0) const;
        std::string getS (std::string_view key, const std::string& fallback = {}) const;
        const nlohmann::json* get (std::string_view key) const;
    };

    struct TapeComponent
    {
        virtual ~TapeComponent() = default;

        virtual void prepare (double sampleRate, int blockSize, int numChannels) = 0;
        virtual void reset() = 0;
        virtual void process (juce::AudioBuffer<float>&, juce::MidiBuffer&) = 0;

        /* Live view of the automation-rate controls; null in unit tests. */
        virtual void setRuntimeGlobals (const RuntimeGlobals*) {}

        /* Slot diagnostics; nullopt for cosmetic slots. */
        virtual std::optional<Probe> telemetry() const { return std::nullopt; }

        /* Group delay this slot adds at the current rate. Delay lines and
           linear-phase oversampling filters contribute; the machine sums these
           and reports the total to the host as plugin latency. */
        virtual int latencySamples() const { return 0; }
    };

    struct ComponentFactory
    {
        /* Globals are passed at build time so a component never reaches into
           the processor; the machine rebuilds when a global changes. */
        static std::unique_ptr<TapeComponent> create (const ComponentSpec& spec,
                                                      const nlohmann::json& globals);
    };

    /* Reads a global as a double, with a fallback for older presets. */
    double globalValue (const nlohmann::json& globals, std::string_view key, double fallback);
} // namespace tape
