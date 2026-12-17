#pragma once

// JUCE-free port of Custom-Studio-Tape/native/Source/TapeMachine/
// Performance.h: the role-based CPU budget for the track/master summing
// system, plus the process-wide instance and load accounting.

#include <atomic>

#include "Compat.h"

namespace tape::perf
{
    /*
        Channel instances own the per-track electronics and oxide. They are
        capped harder, skip stages that only make sense once (transport, erase
        head, capstan wow, meters, chassis hum) and may gate silence. The Master
        instance owns the transport, the full machine and the summing section.
        Insert keeps the historical single-plugin behaviour.
    */

    enum class Role
    {
        insert = 0,
        channel = 1,
        master = 2
    };

    enum class Quality
    {
        eco = 0,
        balanced = 1,
        high = 2
    };

    inline Role roleFromIndex (int index)
    {
        return index == 1 ? Role::channel : index == 2 ? Role::master : Role::insert;
    }

    inline Quality qualityFromIndex (int index)
    {
        return index == 0 ? Quality::eco : index == 2 ? Quality::high : Quality::balanced;
    }

    inline const char* roleName (Role role)
    {
        return role == Role::channel ? "channel" : role == Role::master ? "master" : "insert";
    }

    inline const char* qualityName (Quality quality)
    {
        return quality == Quality::eco ? "eco" : quality == Quality::high ? "high" : "balanced";
    }

    struct Budget
    {
        Role role = Role::insert;
        Quality quality = Quality::balanced;
        int requestedFactor = 8;
        int tapeFactor = 8;
        int lineFactor = 2;

        bool includeTransport = true;
        bool includeEraseHead = true;
        bool includeCapstan = true;
        bool includeMeterBridge = true;
        bool includeChassis = true;
        bool silenceGate = false;

        int instances = 1;
    };

    // ---- process-wide accounting ------------------------------------------

    inline std::atomic<int>& instanceCounter()
    {
        static std::atomic<int> counter { 0 };
        return counter;
    }

    inline int registerInstance()
    {
        return instanceCounter().fetch_add (1, std::memory_order_relaxed) + 1;
    }

    inline void unregisterInstance()
    {
        instanceCounter().fetch_sub (1, std::memory_order_relaxed);
    }

    inline int activeInstances()
    {
        return juce::jmax (0, instanceCounter().load (std::memory_order_relaxed));
    }

    inline std::atomic<float>& sharedLoad()
    {
        static std::atomic<float> load { 0.0f };
        return load;
    }

    inline void publishLoad (float measured)
    {
        auto& load = sharedLoad();
        const auto clamped = juce::jlimit (0.0f, 8.0f, measured);
        auto expected = load.load (std::memory_order_relaxed);

        // Several instances publish concurrently; a plain load/store would
        // lose updates. Lock-free and allocation-free.
        while (! load.compare_exchange_weak (expected,
                                            expected + 0.1f * (clamped - expected),
                                            std::memory_order_relaxed))
        {
        }
    }

    inline float currentLoad()
    {
        return sharedLoad().load (std::memory_order_relaxed);
    }

    // ---- budget ------------------------------------------------------------

    inline Budget makeBudget (Role role, Quality quality, int requestedFactor)
    {
        Budget budget;
        budget.role = role;
        budget.quality = quality;
        budget.requestedFactor = juce::jlimit (2, 16, requestedFactor);
        budget.instances = activeInstances();

        int cap = budget.requestedFactor;

        if (role == Role::channel)
        {
            const int qualityCap = quality == Quality::eco ? 2
                                 : quality == Quality::high ? 8
                                                            : 4;
            cap = juce::jmin (cap, qualityCap);

            // Past a dozen instances, keep tracks at 2x even in High quality.
            if (budget.instances >= 12)
                cap = juce::jmin (cap, 2);
        }

        budget.tapeFactor = juce::jlimit (2, 16, cap);

        // Line amps are low-THD stages: 2x is the most they ever need.
        budget.lineFactor = juce::jmin (budget.tapeFactor, 2);

        budget.includeTransport = role != Role::channel;
        budget.includeEraseHead = role != Role::channel;
        budget.includeCapstan = role != Role::channel;
        budget.includeMeterBridge = role != Role::channel;
        budget.includeChassis = role != Role::channel;
        budget.silenceGate = role == Role::channel && quality != Quality::high;

        return budget;
    }
}
