// Offline test of the multi-output system: MPCtakt (instrument) + MPCtakt Out (one per bus), run together in both
// possible processing orders with a fake clock.
// Build: g++ -std=c++17 -O2 -pthread -DMPCTAKT_NO_ENTRY -I<sdk>/framework -I<sdk>/framework/dsp bus_test.cpp -o bus_test
// Run  : MPC_PLUGIN_FOLDER=<project folder with Content/> ./bus_test
#define MPCTAKT_NO_ENTRY
#include "../src/MPCtakt.cpp"
#include "../out/src/MPCtaktOut.cpp"
#include <cstdio>
#include <cmath>
#include <chrono>
#include <thread>
#include <unistd.h>

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL  "); std::printf(__VA_ARGS__); std::printf("\n"); } else { std::printf("PASS  "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static int64_t g_now = 1000000000LL;
static int64_t fakeClock() { return g_now; }
constexpr int N = 128;
constexpr double kPeriodNs = (double)N / 44100.0 * 1e9;

static mpc::MidiEvent noteOn(int n, int v, int off = 0) { mpc::MidiEvent e; e.sampleOffset = off; e.data[0] = 0x90; e.data[1] = (uint8_t)n; e.data[2] = (uint8_t)v; e.size = 3; return e; }

template <class P> static int pid(P& p, const char* id) { for (int i = 0; i < p.numParams(); ++i) if (p.param(i).id == id) return i; return -1; }
template <class P> static void setP(P& p, const char* id, float plain) { int i = pid(p, id); p.setNormalised(i, p.param(i).toNormalised(plain)); }

struct Stream { std::vector<float> l; };

static void run(mpc::Plugin& p, std::vector<float>& outL, std::vector<float>& outR, const std::vector<mpc::MidiEvent>& ev)
{
    std::vector<float> l(N, 0.f), r(N, 0.f); float* outs[2] = { l.data(), r.data() };
    mpc::ProcessContext c; c.outputs = outs; c.numOutputs = 2; c.numFrames = N; c.sampleRate = 44100;
    c.midi = const_cast<mpc::MidiEvent*>(ev.data()); c.numMidiEvents = (int)ev.size();
    p.process(c);
    outL.insert(outL.end(), l.begin(), l.end()); outR.insert(outR.end(), r.begin(), r.end());
}

// One instrument + n Out plugins. order: true = Out tracks processed AFTER the instrument in each cycle.
struct Session
{
    MPCtakt* main; MPCtaktOut* out[3]; int nOut;
    std::vector<float> mainL, mainR, outL[3], outR[3];
    bool after; int mode = 0; unsigned rng = 12345;   // mode 0: fixed order, 1: random order each cycle, 2: alternating
    Session(int nOutPlugins, bool afterMain, const char* seg)
    {
        tktbus::segmentName() = seg; tktbus::unlinkSegment(); tktbus::clockFn = &fakeClock;
        main = new MPCtakt(); nOut = nOutPlugins; after = afterMain;
        for (int i = 0; i < nOut; ++i) out[i] = new MPCtaktOut();
        main->prepare(44100, N); for (int i = 0; i < nOut; ++i) out[i]->prepare(44100, N);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
    ~Session() { delete main; for (int i = 0; i < nOut; ++i) delete out[i]; tktbus::unlinkSegment(); }
    void cycle(int k, const std::vector<mpc::MidiEvent>& ev = {})
    {
        const int64_t base = 1000000000LL + (int64_t)((double)k * kPeriodNs);
        const int64_t tMain = after ? base : base + (int64_t)(0.1 * kPeriodNs);
        const int64_t tOut  = after ? base + (int64_t)(0.1 * kPeriodNs) : base;
        auto doMain = [&] { g_now = tMain; run(*main, mainL, mainR, ev); };
        auto doOut  = [&] { g_now = tOut;  for (int i = 0; i < nOut; ++i) run(*out[i], outL[i], outR[i], {}); };
        bool a = after;
        if (mode == 1) { rng = rng * 1103515245u + 12345u; a = (rng >> 16) & 1; }
        if (mode == 2) a = (k & 1);
        if (a) { g_now = base; run(*main, mainL, mainR, ev); g_now = base + (int64_t)(0.1 * kPeriodNs); for (int i = 0; i < nOut; ++i) run(*out[i], outL[i], outR[i], {}); }
        else   { g_now = base; for (int i = 0; i < nOut; ++i) run(*out[i], outL[i], outR[i], {}); g_now = base + (int64_t)(0.1 * kPeriodNs); run(*main, mainL, mainR, ev); }
        return;
        if (after) { doMain(); doOut(); } else { doOut(); doMain(); }
    }
};

// reference: dry output of the instrument(s) with everything on Main and no alignment delay
static std::vector<float> reference(const std::vector<int>& notes, int cycles, int noteCycle)
{
    Session s(0, true, "/mpctakt-test-ref");
    s.main->setNormalised(pid(*s.main, "align"), 1.0f);
    for (int k = 0; k < cycles; ++k)
    {
        std::vector<mpc::MidiEvent> ev; if (k == noteCycle) for (int n : notes) ev.push_back(noteOn(n, 110, 17));
        s.cycle(k, ev);
    }
    return s.mainL;
}
static float maxDiffShifted(const std::vector<float>& got, const std::vector<float>& ref, int shift)
{
    float m = 0; for (size_t i = shift; i < got.size() && i - shift < ref.size(); ++i) m = std::max(m, std::fabs(got[i] - ref[i - shift]));
    return m;
}
static float peak(const std::vector<float>& v) { float m = 0; for (float x : v) m = std::max(m, std::fabs(x)); return m; }

int main()
{
    const int cycles = 160, noteCycle = 70;
    const std::vector<float> dry0 = reference({0}, cycles, noteCycle);
    const std::vector<float> dry1 = reference({1}, cycles, noteCycle);
    CHECK(peak(dry0) > 0.05f && peak(dry1) > 0.05f, "reference signals exist (%.2f, %.2f)", peak(dry0), peak(dry1));

    for (int pass = 0; pass < 2; ++pass)
    {
        const bool after = pass == 0;
        const char* tag = after ? "Out track AFTER the instrument" : "Out track BEFORE the instrument";
        {   // inst 1 -> Bus 1; inst 2 stays on Main. Auto order detection.
            Session s(1, after, "/mpctakt-test-a");
            setP(*s.main, "out01", 1.0f);
            for (int k = 0; k < cycles; ++k) { std::vector<mpc::MidiEvent> ev; if (k == noteCycle) { ev.push_back(noteOn(0, 110, 17)); ev.push_back(noteOn(1, 110, 17)); } s.cycle(k, ev); }
            const float dOut = maxDiffShifted(s.outL[0], dry0, N), dMain = maxDiffShifted(s.mainL, dry1, N);
            CHECK(dOut < 2e-4f, "[%s] Bus 1 reaches the Out plugin = instrument 1 delayed by exactly 1 block (err %.6f)", tag, dOut);
            CHECK(dMain < 1e-6f, "[%s] direct output (instrument 2) is aligned with the buses (err %.6f)", tag, dMain);
            CHECK(peak(s.outL[0]) > 0.05f && peak(s.mainL) > 0.05f, "[%s] both paths are audible", tag);
            CHECK(pid(*s.out[0], "link") >= 0 && s.out[0]->get(pid(*s.out[0], "link")) > 0.5f, "[%s] Link shows the instrument", tag);
            float ph = s.out[0]->get(pid(*s.out[0], "phase"));
            CHECK(after ? ph < 50 : ph > 50, "[%s] measured phase %.0f%%", tag, ph);
            CHECK(s.out[0]->get(pid(*s.out[0], "resync")) < 0.5f, "[%s] no resync in steady state", tag);
        }
        {   // two Out plugins on different buses: isolation and independence
            Session s(2, after, "/mpctakt-test-b");
            setP(*s.main, "out01", 1.0f); setP(*s.main, "out02", 2.0f);
            setP(*s.out[1], "bus", 1.0f);   // choice index 1 = Bus 2
            for (int k = 0; k < cycles; ++k) { std::vector<mpc::MidiEvent> ev; if (k == noteCycle) { ev.push_back(noteOn(0, 110, 17)); ev.push_back(noteOn(1, 110, 17)); } s.cycle(k, ev); }
            CHECK(maxDiffShifted(s.outL[0], dry0, N) < 2e-4f, "[%s] Out on Bus 1 carries only instrument 1", tag);
            CHECK(maxDiffShifted(s.outL[1], dry1, N) < 2e-4f, "[%s] Out on Bus 2 carries only instrument 2", tag);
            CHECK(peak(s.mainL) < 1e-6f, "[%s] nothing left on the direct output", tag);
        }
        {   // forced order, Auto not needed
            Session s(1, after, "/mpctakt-test-c");
            setP(*s.main, "out01", 1.0f); setP(*s.out[0], "order", after ? 1.0f : 2.0f);
            for (int k = 0; k < cycles; ++k) { std::vector<mpc::MidiEvent> ev; if (k == 40) ev.push_back(noteOn(0, 110, 17)); s.cycle(k, ev); }
            const std::vector<float> d = reference({0}, cycles, 40);
            CHECK(maxDiffShifted(s.outL[0], d, N) < 2e-4f, "[%s] forced Order gives the same alignment from the first note", tag);
        }
    }

    for (int mode = 1; mode <= 2; ++mode)
    {   // the MPC changes the processing order from one block to the next (the likely cause of the crackle seen in 0.5)
        Session s(1, true, "/mpctakt-test-r"); s.mode = mode;
        setP(*s.main, "out01", 1.0f);
        for (int k = 0; k < cycles; ++k) { std::vector<mpc::MidiEvent> ev; if (k == noteCycle) { ev.push_back(noteOn(0, 110, 17)); ev.push_back(noteOn(1, 110, 17)); } s.cycle(k, ev); }
        const float dOut = maxDiffShifted(s.outL[0], dry0, N);
        CHECK(dOut < 2e-4f, "[%s order] Bus 1 is exactly instrument 1 delayed by 1 block, no skipped or repeated audio (err %.6f)", mode == 1 ? "random" : "alternating", dOut);
        CHECK(maxDiffShifted(s.mainL, dry1, N) < 1e-6f, "[%s order] direct output stays aligned", mode == 1 ? "random" : "alternating");
    }

    {   // the 16th bus
        Session s(1, true, "/mpctakt-test-16");
        setP(*s.main, "out01", 16.0f); setP(*s.out[0], "bus", 15.0f);
        for (int k = 0; k < cycles; ++k) { std::vector<mpc::MidiEvent> ev; if (k == noteCycle) ev.push_back(noteOn(0, 110, 17)); s.cycle(k, ev); }
        CHECK(maxDiffShifted(s.outL[0], dry0, N) < 2e-4f, "Bus 16 reaches an Out set to Bus 16");
    }

    {   // Align Off and no routing
        Session s(1, true, "/mpctakt-test-d");
        for (int k = 0; k < cycles; ++k) { std::vector<mpc::MidiEvent> ev; if (k == noteCycle) ev.push_back(noteOn(0, 110, 17)); s.cycle(k, ev); }
        CHECK(maxDiffShifted(s.mainL, dry0, 0) < 1e-6f, "without any bus routing the direct output is not delayed");
        CHECK(peak(s.outL[0]) < 1e-6f, "an Out plugin with nothing routed is silent");
    }
    {
        Session s(1, true, "/mpctakt-test-e");
        setP(*s.main, "out01", 1.0f); setP(*s.main, "align", 1.0f);
        for (int k = 0; k < cycles; ++k) { std::vector<mpc::MidiEvent> ev; if (k == noteCycle) ev.push_back(noteOn(0, 110, 17)); s.cycle(k, ev); }
        CHECK(maxDiffShifted(s.outL[0], dry0, N) < 2e-4f, "Align Off does not change the bus path");
    }
    {   // mute, level, instrument absent
        Session s(1, true, "/mpctakt-test-f");
        setP(*s.main, "out01", 1.0f); setP(*s.out[0], "mute", 1.0f);
        for (int k = 0; k < 100; ++k) { std::vector<mpc::MidiEvent> ev; if (k == 60) ev.push_back(noteOn(0, 110, 17)); s.cycle(k, ev); }
        CHECK(peak(s.outL[0]) < 1e-6f, "Mute silences the Out plugin");
    }
    {
        Session s(1, true, "/mpctakt-test-g");
        setP(*s.main, "out01", 1.0f);
        for (int k = 0; k < 40; ++k) s.cycle(k);
        g_now += 2000000000LL;                       // the instrument stops being processed for 2 s
        std::vector<float> l, r; run(*s.out[0], l, r, {});
        CHECK(peak(l) == 0.0f && s.out[0]->get(pid(*s.out[0], "link")) < 0.5f, "Out goes silent and Link drops when the instrument is gone");
    }
    {   // Out created BEFORE the instrument (the order in which a project may load)
        tktbus::segmentName() = "/mpctakt-test-h"; tktbus::unlinkSegment(); tktbus::clockFn = &fakeClock;
        MPCtaktOut o; o.prepare(44100, N);
        MPCtakt m; m.prepare(44100, N); setP(m, "out01", 1.0f);
        std::vector<float> ol, orr, ml, mr; bool ok = true;
        for (int k = 0; k < 120; ++k)
        {
            g_now = 1000000000LL + (int64_t)(k * kPeriodNs);
            std::vector<mpc::MidiEvent> ev; if (k == 60) ev.push_back(noteOn(0, 110, 17));
            run(m, ml, mr, ev); g_now += (int64_t)(0.1 * kPeriodNs); run(o, ol, orr, {});
        }
        CHECK(peak(ol) > 0.05f, "an Out plugin that loaded before the instrument still receives audio"); (void)ok;
        tktbus::unlinkSegment();
    }
    {   // timing of the audio thread
        Session s(1, true, "/mpctakt-test-i");
        setP(*s.main, "out01", 1.0f);
        std::vector<mpc::MidiEvent> ev; for (int k = 0; k < 16; ++k) ev.push_back(noteOn(k, 100, k));
        s.cycle(0, ev);
        auto t0 = std::chrono::steady_clock::now();
        for (int k = 1; k <= 300; ++k) s.cycle(k);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 300.0;
        double budget = N / 44100.0 * 1000.0;
        CHECK(ms < budget * 0.5, "instrument + bus + Out: %.3f ms per block = %.1f%% of the %.2f ms budget (desktop CPU)", ms, 100 * ms / budget, budget);
    }
    tktbus::unlinkSegment();
    std::printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
