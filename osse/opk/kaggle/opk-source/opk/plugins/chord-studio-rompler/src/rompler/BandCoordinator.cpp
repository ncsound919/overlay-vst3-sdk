#include "BandCoordinator.h"

#include <chrono>
#include <cstring>

namespace romp {
namespace {
double nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

void copyBandId(char* dest, std::size_t capacity, const std::string& id) {
    const std::size_t n = std::min(capacity - 1, id.size());
    std::memcpy(dest, id.data(), n);
    dest[n] = '\0';
}
} // namespace

BandCoordinator& BandCoordinator::getInstance() {
    static BandCoordinator instance;
    return instance;
}

void BandCoordinator::publishRelayLocked() const {
    const BandMemberState* leader = nullptr;
    for (const auto& [id, m] : members) {
        if (m.isLeader) {
            leader = &m;
            break;
        }
    }
    if (leader == nullptr && !members.empty()) {
        leader = &members.begin()->second;
    }

    RelaySnapshot next;
    if (leader != nullptr) {
        copyBandId(next.bandId, sizeof(next.bandId), leader->bandId);
        next.valid = true;
        next.progression = leader->progression;
    }

    const std::uint32_t seq = relaySeq.load(std::memory_order_relaxed);
    relaySeq.store(seq + 1, std::memory_order_release); // odd: writing
    relay[seq & 1u] = next;
    relaySeq.store(seq + 2, std::memory_order_release); // even: done
}

bool BandCoordinator::readLeaderProgression(const char* bandId, ChordSnapshot& out) const noexcept {
    for (int attempt = 0; attempt < 2; ++attempt) {
        const std::uint32_t s1 = relaySeq.load(std::memory_order_acquire);
        if ((s1 & 1u) != 0) continue;
        const RelaySnapshot& snap = relay[s1 & 1u];
        const bool match = snap.valid && bandId != nullptr &&
                           std::strncmp(snap.bandId, bandId, sizeof(snap.bandId)) == 0;
        if (match) out = snap.progression;
        const std::uint32_t s2 = relaySeq.load(std::memory_order_acquire);
        if (s1 == s2) return match;
    }
    return false;
}

void BandCoordinator::registerOrUpdate(const BandMemberState& state) {
    const std::lock_guard<std::mutex> guard(lock);
    members[state.instanceId] = state;
    // Ensure only one leader per band if this one claims leadership.
    if (state.isLeader) {
        for (auto& [id, m] : members) {
            if (id != state.instanceId && m.bandId == state.bandId) m.isLeader = false;
        }
    }
    publishRelayLocked();
}

void BandCoordinator::unregister(const std::string& instanceId) {
    const std::lock_guard<std::mutex> guard(lock);
    members.erase(instanceId);
    publishRelayLocked();
}

void BandCoordinator::setLeader(const std::string& bandId, const std::string& instanceId) {
    const std::lock_guard<std::mutex> guard(lock);
    for (auto& [id, m] : members) {
        if (m.bandId == bandId) m.isLeader = (id == instanceId);
    }
    publishRelayLocked();
}

BandMemberState BandCoordinator::getLeaderState(const std::string& bandId) const {
    const std::lock_guard<std::mutex> guard(lock);
    for (const auto& [id, m] : members) {
        if (m.bandId == bandId && m.isLeader) return m;
    }
    // Fallback: first member in band.
    for (const auto& [id, m] : members) {
        if (m.bandId == bandId) return m;
    }
    return {};
}

BandSnapshot BandCoordinator::getSnapshot(const std::string& bandId,
                                          const std::string& selfId) const {
    const std::lock_guard<std::mutex> guard(lock);
    BandSnapshot snap;
    snap.bandId = bandId;
    snap.selfId = selfId;
    const double now = nowMs();
    for (const auto& [id, m] : members) {
        if (m.bandId != bandId) continue;
        if ((now - m.lastSeenMs) > 10000.0 && id != selfId) continue; // stale
        snap.members.push_back(m);
        if (m.isLeader) {
            snap.hasLeader = true;
            snap.leader = m;
        }
    }
    if (!snap.hasLeader && !snap.members.empty()) {
        snap.hasLeader = true;
        snap.leader = snap.members.front();
    }
    return snap;
}

} // namespace romp
