#pragma once

#include <mutex>
#include <string>
#include <vector>

#include "ChainResolver.h"

namespace mixology
{
    /// Outbound command queue to ChordStudio, speaking the host's real vocabulary:
    /// the overlay-session automix call, the headless agent commands, and the
    /// mixer routes from Data/ChordStudioCapabilities.h.
    ///
    /// Design policy (from the port brief): this is a MESSAGE-THREAD-ONLY object.
    /// The resolver runs on the message thread and enqueues commands here; a
    /// consumer drains them off the audio thread. processBlock NEVER touches this
    /// class, so the audio thread can neither block on it nor allocate in it. It
    /// is disabled by default and must be explicitly enabled before anything is
    /// emitted.
    class ChordStudioBridge
    {
    public:
        void setEnabled (bool shouldBeEnabled) noexcept { enabled_ = shouldBeEnabled; }
        bool isEnabled() const noexcept { return enabled_; }

        /// Enqueue a batch of host commands (message thread only). No-op when disabled.
        void enqueue (const std::vector<HostCommand>& commands);

        /// Remove and return all pending commands.
        std::vector<HostCommand> drain();

        int pendingCount() const;

        // --- Typed helpers for the host surface -----------------------------

        /// The canonical apply path: hand the host a whole
        /// `chordstudio.overlay-session/v1` document (MainComponent_Automix.cpp).
        void applyOverlaySession (const std::string& sessionJson);

        /// Measure / revert the applied session (automixMeasure / automixRevert).
        void measureSession();
        void revertSession();

        /// Ask the host for the current insert chains (getChainState). The
        /// response is delivered to the plugin shell by the host.
        void requestChainState();

        /// Direct mixer routes (Data/ChordStudioCapabilities.h).
        void addInsert (int trackIndex, const std::string& pluginId);
        void addMasterInsert (const std::string& pluginId);
        void setTrackMix (int trackIndex, double gainDb, double pan);
        void setSlotBypass (const std::string& scope, int trackIndex, int index, bool bypass);
        void setChannelRouting (int trackIndex, int sourceChannel, int sourceBus, int outputBus);

        /// Headless agent commands (Source/app/HeadlessBridge.cpp).
        void regenerate (double tempo, int styleId, long long seed);
        void sequenceSummary();
        void renderWav (const std::string& path);
        void exportStems (const std::string& folder);
        void exportMidi (const std::string& path);

    private:
        void push (HostCommand command);

        mutable std::mutex mutex_;
        std::vector<HostCommand> queue_;
        bool enabled_ { false };
    };
}
