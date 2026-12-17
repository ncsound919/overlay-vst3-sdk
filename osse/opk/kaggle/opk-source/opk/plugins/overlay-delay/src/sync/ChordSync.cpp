#include "ChordSync.h"

#include <algorithm>
#include <cstdio>

#if defined (_WIN32)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <process.h>
#else
 #include <fcntl.h>
 #include <sys/mman.h>
 #include <sys/stat.h>
 #include <unistd.h>
#endif

namespace chordsync
{
#if defined (_WIN32)
    std::uint64_t monotonicMs() noexcept
    {
        return (std::uint64_t) ::GetTickCount64();
    }

    static std::uint32_t processId() noexcept
    {
        return (std::uint32_t) ::_getpid();
    }
#else
    std::uint64_t monotonicMs() noexcept
    {
        timespec ts {};
        clock_gettime (CLOCK_MONOTONIC, &ts);
        return (std::uint64_t) ts.tv_sec * 1000ull + (std::uint64_t) (ts.tv_nsec / 1000000);
    }

    static std::uint32_t processId() noexcept
    {
        return (std::uint32_t) ::getpid();
    }
#endif

    std::string Bus::mappingName (int group)
    {
        const int g = group < 0 ? 0 : group;

        // The version is part of the name: a block from another layout is never
        // attached to, it simply does not exist for this build.
#if defined (_WIN32)
        return "Local\\ChordStudio.ChordSync.v" + std::to_string (blockVersion)
             + ".g" + std::to_string (g);
#else
        return "/chordstudio_chordsync_v" + std::to_string (blockVersion)
             + "_g" + std::to_string (g);
#endif
    }

    Bus::~Bus()
    {
        release();
    }

    bool Bus::attach (int group) noexcept
    {
        if (group < 0 || group >= maxGroups)
            return false;

        if (block != nullptr && attachedGroup == group)
            return true;

        release();

        const std::string name = mappingName (group);
        const size_t bytes = sizeof (detail::Block);

#if defined (_WIN32)
        const std::wstring wide (name.begin(), name.end());

        HANDLE h = ::CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                         0, (DWORD) bytes, wide.c_str());

        if (h == nullptr)
            return false;

        const bool already = ::GetLastError() == ERROR_ALREADY_EXISTS;
        void* view = ::MapViewOfFile (h, FILE_MAP_ALL_ACCESS, 0, 0, bytes);

        if (view == nullptr)
        {
            ::CloseHandle (h);
            return false;
        }

        osHandle = (void*) h;
#else
        const int fd = ::shm_open (name.c_str(), O_RDWR | O_CREAT, 0600);

        if (fd < 0)
            return false;

        struct stat st {};

        bool already = true;

        if (::fstat (fd, &st) == 0 && (size_t) st.st_size != bytes)
        {
            if (::ftruncate (fd, (off_t) bytes) != 0)
            {
                ::close (fd);
                return false;
            }

            already = false;
        }

        void* view = ::mmap (nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        ::close (fd);

        if (view == MAP_FAILED)
            return false;

        osHandle = (void*) (std::intptr_t) -1;   // POSIX: nothing to hold open
#endif

        block = static_cast<detail::Block*> (view);
        creator = ! already;
        attachedGroup = group;

        if (creator)
        {
            // Brand-new block: construct it once, then publish it to peers.
            new (block) detail::Block();
            block->magic.store (blockMagic, std::memory_order_release);
            block->version.store (blockVersion, std::memory_order_release);
            block->ready.store (1, std::memory_order_release);
        }
        else
        {
            // Wait (bounded) for the creator to finish initialising.
            for (int i = 0; i < 200; ++i)
            {
                if (block->ready.load (std::memory_order_acquire) != 0
                    && block->magic.load (std::memory_order_acquire) == blockMagic
                    && block->version.load (std::memory_order_acquire) == blockVersion)
                    break;

#if defined (_WIN32)
                ::Sleep (1);
#else
                ::usleep (1000);
#endif
            }

            if (block->magic.load (std::memory_order_acquire) != blockMagic
                || block->version.load (std::memory_order_acquire) != blockVersion)
            {
                release();
                return false;
            }
        }

        // Claim a participant slot. Ids must be unique per *instance*, not per
        // process: two plugin instances in one host share a pid, and a
        // millisecond-resolution stamp can hand them the same id, which would
        // make both believe they lead. The pid is the high part (so ordering is
        // stable and the oldest host wins) and a process-wide counter the low
        // part.
        static std::atomic<std::uint32_t> instanceCounter { 0 };

        const std::uint32_t counter = instanceCounter.fetch_add (1, std::memory_order_relaxed) & 0x3FFu;
        std::uint32_t id = ((processId() & 0x3FFFFFu) << 10) | counter;

        if (id == 0)
            id = 1;

        for (int attempt = 0; attempt < 8 && myId == 0; ++attempt)
        {
            for (int slot = 0; slot < maxParticipants; ++slot)
            {
                std::uint32_t expected = 0;

                if (block->participants[slot].id.compare_exchange_strong (
                        expected, id, std::memory_order_acq_rel))
                {
                    myId = id;
                    block->participants[slot].heartbeat.store (monotonicMs(),
                                                               std::memory_order_release);
                    lastHeartbeat = monotonicMs();
                    break;
                }
            }

            if (myId == 0)
                id += 1u + (std::uint32_t) attempt;   // try a neighbouring id
        }

        if (myId == 0)
        {
            // Every slot is taken. Still usable read-only, so keep the block.
            return true;
        }

        return true;
    }

    void Bus::release() noexcept
    {
        if (block != nullptr)
        {
            if (myId != 0)
            {
                for (int slot = 0; slot < maxParticipants; ++slot)
                {
                    std::uint32_t expected = myId;

                    if (block->participants[slot].id.compare_exchange_strong (
                            expected, 0, std::memory_order_acq_rel))
                    {
                        block->participants[slot].heartbeat.store (0, std::memory_order_release);
                        break;
                    }
                }
            }

#if defined (_WIN32)
            ::UnmapViewOfFile (block);

            if (osHandle != nullptr)
                ::CloseHandle ((HANDLE) osHandle);
#else
            ::munmap (block, sizeof (detail::Block));
#endif
        }

        block = nullptr;
        osHandle = nullptr;
        creator = false;
        myId = 0;
        attachedGroup = -1;
        lastHeartbeat = 0;
    }

    void Bus::detach() noexcept
    {
        release();
    }

    void Bus::heartbeat() noexcept
    {
        if (block == nullptr || myId == 0)
            return;

        const std::uint64_t now = monotonicMs();

        for (int slot = 0; slot < maxParticipants; ++slot)
        {
            if (block->participants[slot].id.load (std::memory_order_acquire) == myId)
            {
                block->participants[slot].heartbeat.store (now, std::memory_order_release);
                break;
            }
        }

        lastHeartbeat = now;

        if (now - lastReap >= 400)
        {
            lastReap = now;
            reap (now, defaultStaleMs);
        }
    }

    void Bus::reap (std::uint64_t nowMs, std::uint64_t staleMs) noexcept
    {
        if (block == nullptr)
            return;

        for (int slot = 0; slot < maxParticipants; ++slot)
        {
            auto& p = block->participants[slot];
            const std::uint32_t id = p.id.load (std::memory_order_acquire);

            if (id == 0 || id == myId)
                continue;

            const std::uint64_t beat = p.heartbeat.load (std::memory_order_acquire);

            if (beat != 0 && nowMs > beat && nowMs - beat > staleMs)
            {
                std::uint32_t expected = id;

                if (p.id.compare_exchange_strong (expected, 0, std::memory_order_acq_rel))
                    p.heartbeat.store (0, std::memory_order_release);
            }
        }
    }

    Bus::Diagnostics Bus::diagnose() const noexcept
    {
        Diagnostics d;
        d.attached = block != nullptr;
        d.myId = myId;

        if (block == nullptr)
            return d;

        d.magic = block->magic.load (std::memory_order_acquire);
        d.version = block->version.load (std::memory_order_acquire);
        d.ready = block->ready.load (std::memory_order_acquire);
        d.seq = block->seq.load (std::memory_order_acquire);
        d.leader = block->leader.load (std::memory_order_acquire);
        d.publishedAt = block->publishedAt.load (std::memory_order_acquire);
        d.bpm = block->bpm.load (std::memory_order_acquire);
        d.ppq = block->ppq.load (std::memory_order_acquire);
        d.participants = participantCount();
        return d;
    }

    std::uint32_t Bus::leaderId() const noexcept
    {
        if (block == nullptr)
            return 0;

        const std::uint64_t now = monotonicMs();
        std::uint32_t best = 0;

        for (int slot = 0; slot < maxParticipants; ++slot)
        {
            const auto& p = block->participants[slot];
            const std::uint32_t id = p.id.load (std::memory_order_acquire);

            if (id == 0)
                continue;

            if (id == myId)
            {
                // Our own heartbeat is current by definition.
                if (best == 0 || id < best)
                    best = id;
                continue;
            }

            const std::uint64_t beat = p.heartbeat.load (std::memory_order_acquire);

            if (beat == 0 || (now > beat && now - beat > defaultStaleMs))
                continue;

            if (best == 0 || id < best)
                best = id;
        }

        return best;
    }

    int Bus::participantCount() const noexcept
    {
        if (block == nullptr)
            return 0;

        const std::uint64_t now = monotonicMs();
        int n = 0;

        for (int slot = 0; slot < maxParticipants; ++slot)
        {
            const auto& p = block->participants[slot];
            const std::uint32_t id = p.id.load (std::memory_order_acquire);

            if (id == 0)
                continue;

            if (id == myId)
            {
                ++n;
                continue;
            }

            const std::uint64_t beat = p.heartbeat.load (std::memory_order_acquire);

            if (beat != 0 && ! (now > beat && now - beat > defaultStaleMs))
                ++n;
        }

        return n;
    }

    void Bus::publish (const Transport& t) noexcept
    {
        if (block == nullptr || ! isLeader())
            return;

        block->seq.fetch_add (1, std::memory_order_acq_rel);   // odd => writing

        block->bpm.store (t.bpm, std::memory_order_relaxed);
        block->ppq.store (t.ppq, std::memory_order_relaxed);
        block->playing.store (t.playing ? 1u : 0u, std::memory_order_relaxed);
        block->timeSigNum.store ((std::uint32_t) std::max (1, t.timeSigNum),
                                 std::memory_order_relaxed);
        block->timeSigDen.store ((std::uint32_t) std::max (1, t.timeSigDen),
                                 std::memory_order_relaxed);
        block->leader.store (myId, std::memory_order_relaxed);
        block->publishedAt.store (monotonicMs(), std::memory_order_relaxed);

        block->seq.fetch_add (1, std::memory_order_acq_rel);   // even => stable
    }

    void Bus::read (Transport& out) const noexcept
    {
        out = {};
        out.valid = false;

        if (block == nullptr)
            return;

        if (block->ready.load (std::memory_order_acquire) == 0
            || block->magic.load (std::memory_order_acquire) != blockMagic
            || block->version.load (std::memory_order_acquire) != blockVersion)
            return;

        // Bounded retries: this may run on the audio thread, so no spinning.
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            const std::uint32_t s1 = block->seq.load (std::memory_order_acquire);

            if ((s1 & 1u) != 0)
                continue;

            const double bpm = block->bpm.load (std::memory_order_relaxed);
            const double ppq = block->ppq.load (std::memory_order_relaxed);
            const std::uint32_t playing = block->playing.load (std::memory_order_relaxed);
            const std::uint32_t num = block->timeSigNum.load (std::memory_order_relaxed);
            const std::uint32_t den = block->timeSigDen.load (std::memory_order_relaxed);
            const std::uint32_t leader = block->leader.load (std::memory_order_relaxed);
            const std::uint64_t at = block->publishedAt.load (std::memory_order_relaxed);

            std::atomic_thread_fence (std::memory_order_acquire);

            const std::uint32_t s2 = block->seq.load (std::memory_order_acquire);

            if (s1 != s2)
                continue;

            if (leader == 0 || at == 0)
                return;

            out.bpm = bpm > 1.0 ? bpm : 120.0;
            out.ppq = ppq;
            out.playing = playing != 0;
            out.timeSigNum = num > 0 ? (int) num : 4;
            out.timeSigDen = den > 0 ? (int) den : 4;
            out.valid = true;
            return;
        }
    }
}
