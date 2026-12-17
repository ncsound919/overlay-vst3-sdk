#pragma once

// Cross-instance band relay: instances in the same Band ID share progression /
// chord state. Ported from the shared chord engine's BandCoordinator without
// JUCE:
//
//   juce::String       -> std::string (map keys, message thread)
//   juce::CriticalSection -> std::mutex
//   juce::var progression -> ChordSnapshot (plain struct)
//
// The audio thread never locks or allocates: the message thread publishes the
// leader's progression through a seqlock that the audio thread reads with a
// fixed-size POD copy.

#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "ChordProgression.h"

namespace romp {

struct BandMemberState {
    std::string instanceId;
    std::string bandId = "Default";
    std::string role = "keys"; // keys, bass, pads, lead, guitar, strings, drums
    std::string instrument = "Rompler";
    bool isLeader = false;
    bool followBand = true;
    double lastSeenMs = 0.0;

    // Shared musical state
    bool hasChord = false;
    int keyRoot = 0;
    int keyScale = 0;
    int styleIndex = 0;
    int currentStep = 0;
    int length = 8;
    std::string detectedSymbol;
    ChordSnapshot progression;
};

struct BandSnapshot {
    std::string bandId;
    std::string selfId;
    std::vector<BandMemberState> members;
    bool hasLeader = false;
    BandMemberState leader;
};

class BandCoordinator {
  public:
    static BandCoordinator& getInstance();

    void registerOrUpdate(const BandMemberState& state);
    void unregister(const std::string& instanceId);
    BandSnapshot getSnapshot(const std::string& bandId, const std::string& selfId) const;
    BandMemberState getLeaderState(const std::string& bandId) const;
    void setLeader(const std::string& bandId, const std::string& instanceId);

    // Audio thread: lock-free read of the published leader progression for a
    // band. Returns false when no leader/member is published for that band.
    bool readLeaderProgression(const char* bandId, ChordSnapshot& out) const noexcept;

  private:
    BandCoordinator() = default;

    struct RelaySnapshot {
        char bandId[64]{};
        bool valid = false;
        ChordSnapshot progression;
    };

    void publishRelayLocked() const;

    mutable std::mutex lock;
    std::map<std::string, BandMemberState> members; // instanceId -> state

    // Seqlock: writer = message thread under `lock`, reader = audio thread.
    mutable std::atomic<std::uint32_t> relaySeq{0};
    mutable RelaySnapshot relay[2];
};

} // namespace romp
