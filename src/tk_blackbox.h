// tk_blackbox.h - MPCtakt's black box (0.53.3): where it was when the MPC crashed or stopped.
//
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 transistor2441
//
// * Crash: a handler for SIGSEGV, SIGBUS, SIGFPE, SIGILL and SIGABRT writes the signal, the address, the program counter
//   (file and offset: "mpctakt-arm64.so + 0x1234"), the call stack, what each MPCtakt thread was doing and the last
//   events, to Content/blackbox.txt, then gives the signal back to the handler that was there before (the MPC's).
// * Stuck: a watchdog thread sees a thread that stays too long in one of MPCtakt's calls (audio > 1.5 s, the host's
//   UI calls > 3 s, the worker > 20 s): it writes the same, with the call stack of that thread (taken by a signal).
// * Alive: every 5 s, the same state in Content/blackbox-alive.txt (overwritten): if the MPC freezes with nothing
//   written, this tells when MPCtakt was last alive and what it was doing.
// Linux only (the MPC); elsewhere everything here does nothing. All of it is lock-free: the audio thread only stores
// a pointer and a time. In a signal handler only write(), open() and the like are used (and backtrace(), preloaded).
#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <chrono>
#if defined(__linux__)
  #include <csignal>
  #include <dlfcn.h>
  #include <execinfo.h>
  #include <fcntl.h>
  #include <pthread.h>
  #include <sys/syscall.h>
  #include <ucontext.h>
  #include <unistd.h>
#endif

namespace tk { namespace bb {

enum Thread { thAudio, thWorker, thHost, thLibrary, kThreads };
inline const char* threadName(int t) { static const char* n[kThreads] = {"audio", "worker", "host UI", "library"}; return t >= 0 && t < kThreads ? n[t] : "?"; }

inline int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// what each thread is doing now: a name (a string literal), an argument, since when (0 = outside MPCtakt)
struct Phase { std::atomic<const char*> what{nullptr}; std::atomic<int> arg{0}; std::atomic<int64_t> since{0}; std::atomic<int64_t> enter{0};
#if defined(__linux__)
    std::atomic<pthread_t> tid{};
#endif
    std::atomic<bool> reported{false}; };
inline Phase g_phase[kThreads];
// rare events (kit loads, saves, page changes...): a ring
struct Event { std::atomic<const char*> what{nullptr}; std::atomic<int> arg{0}; std::atomic<int64_t> ms{0}; std::atomic<int> thread{0}; };
constexpr int kEvents = 64;
inline Event g_ev[kEvents];
inline std::atomic<uint32_t> g_evW{0};
inline int64_t g_t0 = nowMs();
inline char g_path[512] = {0}, g_alive[512] = {0}, g_version[32] = {0};

inline void phase(int t, const char* what, int arg = 0)
{
    Phase& p = g_phase[t];
    p.what.store(what, std::memory_order_relaxed); p.arg.store(arg, std::memory_order_relaxed);
    p.since.store(nowMs(), std::memory_order_relaxed);
}
// entering / leaving one of MPCtakt's calls (the watchdog measures the time inside)
inline void enter(int t)
{
    Phase& p = g_phase[t];
#if defined(__linux__)
    p.tid.store(pthread_self(), std::memory_order_relaxed);
#endif
    p.enter.store(nowMs(), std::memory_order_release);
}
inline void leave(int t) { g_phase[t].enter.store(0, std::memory_order_release); g_phase[t].reported.store(false, std::memory_order_relaxed); }
struct Scope { int t; explicit Scope(int th) : t(th) { enter(t); } ~Scope() { leave(t); } };
inline void event(int t, const char* what, int arg = 0)
{
    const uint32_t w = g_evW.fetch_add(1, std::memory_order_relaxed);
    Event& e = g_ev[w % kEvents];
    e.what.store(what, std::memory_order_relaxed); e.arg.store(arg, std::memory_order_relaxed);
    e.ms.store(nowMs(), std::memory_order_relaxed); e.thread.store(t, std::memory_order_relaxed);
}

#if defined(__linux__)
// ---- writing without the C library's buffers (safe in a signal handler)
struct Out
{
    int fd;
    void s(const char* t) { if (t) { size_t n = std::strlen(t); while (n > 0) { const ssize_t k = ::write(fd, t, n); if (k <= 0) return; t += k; n -= (size_t)k; } } }
    void u(uint64_t v, int base = 10, int width = 0)
    {
        char b[24]; int n = 0;
        do { const int d = (int)(v % (uint64_t)base); b[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= (uint64_t)base; } while (v && n < 22);
        while (n < width && n < 22) b[n++] = '0';
        char r[24]; for (int i = 0; i < n; ++i) r[i] = b[n - 1 - i]; r[n] = 0; s(r);
    }
    void i(int64_t v) { if (v < 0) { s("-"); u((uint64_t)(-v)); } else u((uint64_t)v); }
    void x(uint64_t v) { s("0x"); u(v, 16); }
    void where(void* pc)   // "file + 0xoffset (symbol + 0x..)"
    {
        Dl_info di;
        if (pc && dladdr(pc, &di) && di.dli_fname)
        {
            const char* f = std::strrchr(di.dli_fname, '/'); s(f ? f + 1 : di.dli_fname);
            s(" + "); x((uint64_t)((uintptr_t)pc - (uintptr_t)di.dli_fbase));
            if (di.dli_sname) { s("  ("); s(di.dli_sname); s(" + "); x((uint64_t)((uintptr_t)pc - (uintptr_t)di.dli_saddr)); s(")"); }
        }
        else { x((uint64_t)(uintptr_t)pc); s(" (?)"); }
    }
};

inline void writeState(Out& o)
{
    const int64_t now = nowMs();
    o.s("threads (time inside MPCtakt's call, what it does, since):\n");
    for (int t = 0; t < kThreads; ++t)
    {
        const Phase& p = g_phase[t];
        const int64_t en = p.enter.load(std::memory_order_acquire), si = p.since.load(std::memory_order_relaxed);
        o.s("  "); o.s(threadName(t)); o.s(": ");
        if (en) { o.s("inside for "); o.i(now - en); o.s(" ms"); } else o.s("outside");
        const char* w = p.what.load(std::memory_order_relaxed);
        o.s(", last: "); o.s(w ? w : "-"); o.s(" "); o.i(p.arg.load(std::memory_order_relaxed));
        if (si) { o.s(", "); o.i(now - si); o.s(" ms ago"); }
        o.s("\n");
    }
    o.s("last events (seconds since start):\n");
    const uint32_t w = g_evW.load(std::memory_order_relaxed);
    for (uint32_t k = w > (uint32_t)kEvents ? w - kEvents : 0; k < w; ++k)
    {
        const Event& e = g_ev[k % kEvents];
        const char* what = e.what.load(std::memory_order_relaxed); if (!what) continue;
        const int64_t ms = e.ms.load(std::memory_order_relaxed) - g_t0;
        o.s("  "); o.i(ms / 1000); o.s("."); o.u((uint64_t)(ms % 1000), 10, 3); o.s(" "); o.s(threadName(e.thread.load(std::memory_order_relaxed)));
        o.s(": "); o.s(what); o.s(" "); o.i(e.arg.load(std::memory_order_relaxed)); o.s("\n");
    }
}
inline void writeStack(Out& o, void* pc)
{
    o.s("stack:\n");
    if (pc) { o.s("  pc  "); o.where(pc); o.s("\n"); }
    void* fr[48]; const int n = backtrace(fr, 48);
    for (int k = 0; k < n; ++k) { o.s("  #"); o.u((uint64_t)k, 10, 2); o.s(" "); o.where(fr[k]); o.s("\n"); }
}
inline void* pcOf(void* uctx)
{
    if (!uctx) return nullptr;
    const ucontext_t* uc = static_cast<const ucontext_t*>(uctx);
#if defined(__aarch64__)
    return (void*)(uintptr_t)uc->uc_mcontext.pc;
#elif defined(__arm__)
    return (void*)(uintptr_t)uc->uc_mcontext.arm_pc;
#elif defined(__x86_64__)
    return (void*)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#else
    return nullptr;
#endif
}
inline int dumpSignal() { return SIGRTMIN + 7; }
inline const int kFatal[5] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT};
inline struct sigaction g_old[5];
inline struct sigaction g_oldDump;
inline std::atomic<int> g_users{0};
inline std::atomic<bool> g_inHandler{false};

inline void header(Out& o, const char* what)
{
    o.s("\n=== MPCtakt "); o.s(g_version); o.s(" black box: "); o.s(what); o.s(" (thread "); o.i((int64_t)syscall(SYS_gettid));
    o.s(", "); o.i((nowMs() - g_t0) / 1000); o.s(" s after the start)\n");
    Dl_info di; if (dladdr((void*)&header, &di) && di.dli_fname) { o.s("MPCtakt: "); o.s(di.dli_fname); o.s(" at "); o.x((uint64_t)(uintptr_t)di.dli_fbase); o.s("\n"); }
}
inline void onFatal(int sig, siginfo_t* si, void* uctx)
{
    if (!g_inHandler.exchange(true))
    {
        const int fd = ::open(g_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0)
        {
            Out o{fd};
            const char* nm = sig == SIGSEGV ? "SIGSEGV (bad memory access)" : sig == SIGBUS ? "SIGBUS" : sig == SIGFPE ? "SIGFPE"
                           : sig == SIGILL ? "SIGILL" : sig == SIGABRT ? "SIGABRT (abort)" : "signal";
            header(o, "CRASH");
            o.s("signal: "); o.s(nm); if (si) { o.s(" at address "); o.x((uint64_t)(uintptr_t)si->si_addr); } o.s("\n");
            writeStack(o, pcOf(uctx));
            writeState(o);
            ::fsync(fd); ::close(fd);
        }
    }
    for (int k = 0; k < 5; ++k) if (kFatal[k] == sig) { sigaction(sig, &g_old[k], nullptr); break; }   // back to the MPC's handler
    if (sig == SIGABRT || (si && si->si_code <= 0)) raise(sig);   // sent, not a fault: send it again; a fault happens again on return
}
inline void onDump(int, siginfo_t*, void* uctx)   // asked by the watchdog: this thread's stack
{
    const int fd = ::open(g_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    Out o{fd}; o.s("stack of the stuck thread (tid "); o.i((int64_t)syscall(SYS_gettid)); o.s("):\n");
    writeStack(o, pcOf(uctx));
    ::fsync(fd); ::close(fd);
}

// ---- the watchdog
inline std::atomic<bool> g_watch{false};
inline std::thread g_watchThread;
inline void watchLoop()
{
    const int64_t limit[kThreads] = {1500, 20000, 3000, 0};
    int64_t aliveAt = 0;
    while (g_watch.load())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const int64_t now = nowMs();
        for (int t = 0; t < kThreads; ++t)
        {
            Phase& p = g_phase[t];
            const int64_t en = p.enter.load(std::memory_order_acquire);
            if (!limit[t] || !en || now - en < limit[t] || p.reported.exchange(true)) continue;
            const int fd = ::open(g_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (fd < 0) continue;
            Out o{fd};
            header(o, "STUCK");
            o.s("the "); o.s(threadName(t)); o.s(" thread has been inside one of MPCtakt's calls for "); o.i(now - en); o.s(" ms\n");
            writeState(o);
            ::close(fd);
            pthread_kill(p.tid.load(), dumpSignal());   // its stack follows
        }
        if (now - aliveAt >= 5000)
        {
            aliveAt = now;
            const int fd = ::open(g_alive, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) { Out o{fd}; header(o, "alive"); writeState(o); ::close(fd); }
        }
    }
}

inline void install(const std::string& crashPath, const std::string& alivePath, const char* version)
{
    if (g_users.fetch_add(1) > 0) return;
    std::strncpy(g_path, crashPath.c_str(), sizeof g_path - 1);
    std::strncpy(g_alive, alivePath.c_str(), sizeof g_alive - 1);
    std::strncpy(g_version, version, sizeof g_version - 1);
    void* fr[2]; backtrace(fr, 2);   // loads libgcc now, not in a handler
    struct sigaction sa; std::memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = onFatal; sa.sa_flags = SA_SIGINFO | SA_ONSTACK; sigemptyset(&sa.sa_mask);
    for (int k = 0; k < 5; ++k) sigaction(kFatal[k], &sa, &g_old[k]);
    struct sigaction sd; std::memset(&sd, 0, sizeof sd);
    sd.sa_sigaction = onDump; sd.sa_flags = SA_SIGINFO | SA_RESTART; sigemptyset(&sd.sa_mask);
    sigaction(dumpSignal(), &sd, &g_oldDump);
    g_watch.store(true);
    g_watchThread = std::thread(watchLoop);
}
inline void uninstall()
{
    if (g_users.fetch_sub(1) != 1) return;
    g_watch.store(false);
    if (g_watchThread.joinable()) g_watchThread.join();
    // the plugin's code goes away: our handlers too (unless someone has put theirs over ours since)
    for (int k = 0; k < 5; ++k) { struct sigaction cur; if (sigaction(kFatal[k], nullptr, &cur) == 0 && cur.sa_sigaction == onFatal) sigaction(kFatal[k], &g_old[k], nullptr); }
    { struct sigaction cur; if (sigaction(dumpSignal(), nullptr, &cur) == 0 && cur.sa_sigaction == onDump) sigaction(dumpSignal(), &g_oldDump, nullptr); }
}
#else
inline void install(const std::string&, const std::string&, const char*) {}
inline void uninstall() {}
#endif

}}  // namespace tk::bb
