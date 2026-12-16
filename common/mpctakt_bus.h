// MPCtakt audio bus: 16 stereo buses carried from the MPCtakt instrument to "MPCtakt Out" plugins on other tracks.
//
// WHY: on the MPC (standalone, OS 3.10.x) a plugin's outputs 3..N are discarded (SDK issue #48), so one plugin
// instance can only feed one mixer track. Several plugins in the same MPC process can exchange audio through POSIX
// shared memory (the technique used by driftLoop / driftLoop In). The Out plugin of a track plays one bus, so that
// track can have its own insert effects, sends, Mother Ducker (sidechain), volume and output.
//
//   Writer (MPCtakt):   tktbus::Segment* s = tktbus::open();  ...  begin(s, n, nowNs)  /  put(...)  /  commit(s, n)
//   Reader (MPCtakt Out): the same open(); read(s, bus, n, delayFrames, l, r)
//
// open() / close(): constructor or worker thread only (system calls).   begin/put/commit/read: audio thread, no
// allocation, no locks.
//
// LATENCY: the Out plugin always plays the block that the instrument produced ONE cycle earlier. It keeps its own read
// position, advanced by exactly one block per call, so the order in which the MPC processes the tracks (before, after,
// changing from block to block, or on another core at the same time) cannot make it skip or repeat audio. It only
// re-anchors (with a crossfade) when the read position becomes unsafe or is clearly off for several blocks.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>

#if !defined(_WIN32)
  #include <fcntl.h>
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

namespace tktbus {

constexpr uint32_t kMagic    = 0x53424B54u;   // 'TKBS'
constexpr uint32_t kVersion  = 4;   // 3: 16 buses; 4 (0.35): + 4 send outputs
constexpr int      kPadBuses = 16;  // Bus 1..16: where pads (and effects) can go
constexpr int      kSends    = 4;   // Send 1..4 (0.35): post-fader sends of the pads, for an MPC submix / return
constexpr int      kBuses    = kPadBuses + kSends;
constexpr uint32_t kCapacity = 16384;         // frames per bus (power of two): 0.37 s at 44.1 kHz
constexpr uint32_t kMask     = kCapacity - 1;

struct Header
{
    uint32_t magic, version, capacity, buses;
    std::atomic<uint64_t> writePos;       // frames written so far (all buses advance together)
    std::atomic<uint64_t> curStart;       // first frame of the block the instrument is writing now (set in begin())
    std::atomic<int64_t>  lastStartNs;    // monotonic clock at the start of the instrument's last process() call
    std::atomic<int32_t>  lastFrames;     // frames of that call
    std::atomic<uint32_t> blocks;         // process() calls of the instrument
    std::atomic<uint32_t> writers;        // instrument instances that hold the segment (diagnostics; one is expected)
};

struct Segment
{
    Header h;
    float  data[kBuses][2][kCapacity];
};

// ---- clock (replaceable so that tests can fake time) --------------------------------------------
inline int64_t systemNowNs()
{
    timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
inline int64_t (*clockFn)() = &systemNowNs;
inline int64_t nowNs() { return clockFn(); }

inline const char*& segmentName() { static const char* n = "/mpctakt-bus4"; return n; }   // tests may change it

#if !defined(_WIN32)
// Create (first caller) or attach (later callers). nullptr on failure.
inline Segment* open()
{
    const int fd = shm_open(segmentName(), O_CREAT | O_RDWR, 0666);
    if (fd < 0) return nullptr;
    struct stat st;
    if (fstat(fd, &st) != 0 || (size_t)st.st_size < sizeof(Segment))
        if (ftruncate(fd, (off_t)sizeof(Segment)) != 0) { ::close(fd); return nullptr; }
    void* p = mmap(nullptr, sizeof(Segment), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED) return nullptr;
    Segment* s = static_cast<Segment*>(p);
    if (s->h.magic != kMagic || s->h.version != kVersion)
    {
        std::memset(static_cast<void*>(s), 0, sizeof(Segment));
        s->h.capacity = kCapacity; s->h.buses = kBuses; s->h.version = kVersion;
        std::atomic_thread_fence(std::memory_order_release);
        s->h.magic = kMagic;
    }
    return s;
}
inline void close(Segment* s) { if (s) munmap(static_cast<void*>(s), sizeof(Segment)); }
inline void unlinkSegment() { shm_unlink(segmentName()); }
#else
inline Segment* open() { return nullptr; }
inline void close(Segment*) {}
inline void unlinkSegment() {}
#endif

// ---- writer (audio thread) -----------------------------------------------------------------------
// Call once per process(): stamps the block. Returns the position of the first frame of the block.
inline uint64_t begin(Segment* s, int n, int64_t startNs)
{
    const uint64_t pos = s->h.writePos.load(std::memory_order_relaxed);
    s->h.curStart.store(pos, std::memory_order_relaxed);
    s->h.lastFrames.store(n, std::memory_order_relaxed);
    s->h.lastStartNs.store(startNs, std::memory_order_release);
    return pos;
}
// Copy n frames of one bus (always write all 8 buses, silence included, so no stale lap is ever read).
inline void put(Segment* s, int bus, uint64_t pos, const float* l, const float* r, int n)
{
    for (int i = 0; i < n; ++i)
    {
        const uint32_t k = (uint32_t)((pos + (uint64_t)i) & kMask);
        s->data[bus][0][k] = l[i];
        s->data[bus][1][k] = r[i];
    }
}
// Publish the block (after all put() calls).
inline void commit(Segment* s, uint64_t pos, int n)
{
    s->h.blocks.fetch_add(1, std::memory_order_relaxed);
    s->h.writePos.store(pos + (uint64_t)n, std::memory_order_release);
}

// ---- reader (audio thread) -----------------------------------------------------------------------
// Reads n frames of a bus starting at absolute frame `pos`. The caller guarantees the frames are committed.
inline void readAt(const Segment* s, int bus, uint64_t pos, int n, float* l, float* r)
{
    for (int i = 0; i < n; ++i)
    {
        const uint32_t k = (uint32_t)((pos + (uint64_t)i) & kMask);
        l[i] = s->data[bus][0][k];
        r[i] = s->data[bus][1][k];
    }
}

// (older API, kept for tests) Reads n frames of a bus that start `delay` frames before the newest written frame. Returns false (and writes
// silence) if that data does not exist yet.
inline bool read(const Segment* s, int bus, int n, uint64_t delay, float* l, float* r)
{
    const uint64_t w = s->h.writePos.load(std::memory_order_acquire);
    if (w < delay || delay < (uint64_t)n) { for (int i = 0; i < n; ++i) l[i] = r[i] = 0.0f; return false; }
    const uint64_t p = w - delay;
    for (int i = 0; i < n; ++i)
    {
        const uint32_t k = (uint32_t)((p + (uint64_t)i) & kMask);
        l[i] = s->data[bus][0][k];
        r[i] = s->data[bus][1][k];
    }
    return true;
}

// Where in the cycle does this call happen, relative to the instrument's last call? 0 = just after it (the Out
// track is processed AFTER the instrument), close to 1 = just before the next one (processed BEFORE it).
inline float phase(const Segment* s, int64_t nowNs_, double periodNs)
{
    const int64_t dt = nowNs_ - s->h.lastStartNs.load(std::memory_order_relaxed);
    if (dt < 0 || periodNs <= 0.0) return 0.0f;
    double f = (double)dt / periodNs;
    f -= (double)(long)f;                 // wrap into [0, 1)
    return (float)f;
}

} // namespace tktbus
