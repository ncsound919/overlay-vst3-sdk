// PitchSync.h - cross-instance pitch sync over named shared memory.
//
// Ported from PitchO's Source/Plugin/PitchSync.h. JUCE-free: the platform
// primitives are used directly (Windows shared memory, POSIX shm).
//
// Any instance can be a Master (publishes pitch / transpose / key / scale) or a
// Follower (mirrors the master). Instances find each other through a named
// shared-memory block, so it works across tracks and processes.
//
// The shared struct is a seqlock: the writer bumps a sequence counter before
// and after writing, the reader retries until it sees a stable even sequence.
// No locks, no allocation after open(), safe to call from the audio thread.
#pragma once

#include <atomic>
#include <cstdint>
#include <new>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX // windows.h's min/max macros break std::min/std::max
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pitcho {

struct SyncSnapshot {
    float pitch = 0.f;
    float transpose = 0.f;
    int keyRoot = 0;
    int scaleType = 1;
    std::uint32_t revision = 0;
};

class PitchSyncHub {
  public:
    PitchSyncHub() = default;
    ~PitchSyncHub() { close(); }

    PitchSyncHub(const PitchSyncHub&) = delete;
    PitchSyncHub& operator=(const PitchSyncHub&) = delete;

    // Opens (or creates) the shared block. Call from the message thread only.
    bool open(bool asWriter) {
        close();

#if defined(_WIN32)
        HANDLE handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                          static_cast<DWORD>(sizeof(SharedState)),
                                          L"PitchO_PitchSync_v1");
        if (handle == nullptr) return false;

        const bool created = GetLastError() != ERROR_ALREADY_EXISTS;
        void* view = MapViewOfFile(handle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedState));
        if (view == nullptr) {
            CloseHandle(handle);
            return false;
        }
        // The handle must stay open: closing it drops the name even while a view
        // exists, and other instances would then create a separate block.
        handle_ = handle;
#else
        const char* name = "/PitchO_PitchSync_v1";
        int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0666);
        const bool created = fd >= 0;
        if (fd < 0) fd = shm_open(name, O_RDWR, 0666);
        if (fd < 0) return false;

        if (ftruncate(fd, static_cast<off_t>(sizeof(SharedState))) != 0) {
            ::close(fd);
            return false;
        }

        void* view = mmap(nullptr, sizeof(SharedState), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        ::close(fd);
        if (view == MAP_FAILED) return false;
#endif
        // SharedState holds std::atomic members, so memset over it would be UB.
        // Construct it once, while we are the only instance attached: the OS
        // mapping is page-aligned and this runs before another process can open it.
        if (created) new (view) SharedState{};

        view_ = view;
        writer_ = asWriter;
        return true;
    }

    void close() {
        if (view_ != nullptr) {
#if defined(_WIN32)
            UnmapViewOfFile(view_);
#else
            munmap(view_, sizeof(SharedState));
#endif
        }
        view_ = nullptr;

#if defined(_WIN32)
        if (handle_ != nullptr) {
            CloseHandle(handle_);
            handle_ = nullptr;
        }
#endif
        writer_ = false;
    }

    bool isOpen() const { return view_ != nullptr; }
    bool isWriter() const { return writer_; }

    // Audio thread. Exactly one instance should be Master: the seqlock has a
    // single-writer assumption (two masters can interleave and produce torn reads).
    void publish(const SyncSnapshot& s) {
        if (view_ == nullptr || !writer_) return;

        auto* st = state();
        auto seq = st->seq.load(std::memory_order_relaxed);
        seq &= ~1u; // recover if a dead writer left it odd
        st->seq.store(seq + 1, std::memory_order_relaxed); // odd: write in progress
        std::atomic_thread_fence(std::memory_order_release);

        st->pitch.store(s.pitch, std::memory_order_relaxed);
        st->transpose.store(s.transpose, std::memory_order_relaxed);
        st->keyRoot.store(s.keyRoot, std::memory_order_relaxed);
        st->scaleType.store(s.scaleType, std::memory_order_relaxed);
        st->revision.store(s.revision, std::memory_order_relaxed);

        std::atomic_thread_fence(std::memory_order_release);
        st->seq.store(seq + 2, std::memory_order_relaxed); // even: consistent
    }

    // Audio thread: returns false if no consistent snapshot could be read.
    bool read(SyncSnapshot& out) const {
        if (view_ == nullptr) return false;

        auto* st = state();
        for (int attempt = 0; attempt < 8; ++attempt) {
            const auto s0 = st->seq.load(std::memory_order_acquire);
            if ((s0 & 1u) != 0) continue;

            const SyncSnapshot tmp{st->pitch.load(std::memory_order_relaxed),
                                   st->transpose.load(std::memory_order_relaxed),
                                   static_cast<int>(st->keyRoot.load(std::memory_order_relaxed)),
                                   static_cast<int>(st->scaleType.load(std::memory_order_relaxed)),
                                   st->revision.load(std::memory_order_relaxed)};

            std::atomic_thread_fence(std::memory_order_acquire);
            if (st->seq.load(std::memory_order_relaxed) == s0) {
                out = tmp;
                return true;
            }
        }
        return false;
    }

  private:
    // Lock-free atomics so the block is safe to share across processes.
    struct SharedState {
        std::atomic<std::uint32_t> seq{0};
        std::atomic<float> pitch{0.f};
        std::atomic<float> transpose{0.f};
        std::atomic<std::int32_t> keyRoot{0};
        std::atomic<std::int32_t> scaleType{1};
        std::atomic<std::uint32_t> revision{0};
    };

    static_assert(std::atomic<std::uint32_t>::is_always_lock_free,
                  "shared sync state must be lock-free");
    static_assert(std::atomic<float>::is_always_lock_free,
                  "shared sync state must be lock-free");

    SharedState* state() const { return static_cast<SharedState*>(view_); }

    void* view_ = nullptr;
#if defined(_WIN32)
    HANDLE handle_ = nullptr;
#endif
    bool writer_ = false;
};

} // namespace pitcho
