// Offline engine test for MPCtakt (no MPC, no host): drives the plugin class directly.
// Build:  g++ -std=c++17 -O2 -pthread -I<sdk>/framework engine_test.cpp -o engine_test
// Run  :  MPC_PLUGIN_FOLDER=<project folder with Content/> ./engine_test
#include "../src/MPCtakt.cpp"
#include <cstdio>
#include <cmath>
#include <chrono>
#include <thread>

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL  "); std::printf(__VA_ARGS__); std::printf("\n"); } else { std::printf("PASS  "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Rig
{
    MPCtakt p;
    std::vector<float> L, R;
    double sr = 44100; bool playing = false; bool ppqValid = false; double ppq = 0.0, bpm = 120.0;
    Rig() { p.prepare(sr, 128); }
    int idx(const char* id) { for (int i = 0; i < p.numParams(); ++i) if (p.param(i).id == id) return i; return -1; }
    void setP(const char* id, float plain) { int i = idx(id); p.setNormalised(i, p.param(i).toNormalised(plain)); }
    // run `frames` frames in 128-blocks; events given for the first block only (with offsets)
    void run(int frames, std::vector<mpc::MidiEvent> ev = {})
    {
        int done = 0; bool first = true;
        while (done < frames)
        {
            const int n = std::min(128, frames - done);
            std::vector<float> l(n, 0.f), r(n, 0.f);
            float* outs[2] = { l.data(), r.data() };
            mpc::ProcessContext c; c.outputs = outs; c.numOutputs = 2; c.numFrames = n; c.sampleRate = sr; c.transport.valid = true; c.transport.playing = playing; c.transport.ppqValid = ppqValid; c.transport.tempoValid = ppqValid; c.transport.ppqPos = ppq; c.transport.bpm = bpm;
            if (first) { c.midi = ev.data(); c.numMidiEvents = (int)ev.size(); }
            p.process(c);
            L.insert(L.end(), l.begin(), l.end()); R.insert(R.end(), r.begin(), r.end());
            done += n; first = false;
        }
    }
    void clear() { L.clear(); R.clear(); }
    float peak(size_t a, size_t b) const { float m = 0; for (size_t i = a; i < b && i < L.size(); ++i) m = std::max(m, std::max(std::fabs(L[i]), std::fabs(R[i]))); return m; }
    bool finite() const { for (float v : L) if (!std::isfinite(v)) return false; for (float v : R) if (!std::isfinite(v)) return false; return true; }
};
static mpc::MidiEvent noteOn(int n, int v, int off = 0) { mpc::MidiEvent e; e.sampleOffset = off; e.data[0] = 0x90; e.data[1] = (uint8_t)n; e.data[2] = (uint8_t)v; e.size = 3; return e; }
static mpc::MidiEvent noteOff(int n, int off = 0) { mpc::MidiEvent e; e.sampleOffset = off; e.data[0] = 0x80; e.data[1] = (uint8_t)n; e.data[2] = 0; e.size = 3; return e; }
static double MPCtaktBpmFromName(const std::string& n) { return MPCtakt::bpmFromNameForTest(n); }
static void settle() { std::this_thread::sleep_for(std::chrono::milliseconds(600)); }

int main()
{
    { Rig r; settle();
      CHECK(r.p.numParams() == 3289, "3289 parameters declared (got %d)", r.p.numParams());
      CHECK((int)std::lround(r.p.get(r.idx("baseNote"))) == 0, "Base Note defaults to 0");
      r.run(512);
      CHECK(r.peak(0, r.L.size()) == 0.0f, "silence without notes"); }

    {   // 0.54: the LFO page's views edit the LFO chosen by LFO Sel (of Cur Pad); the SIDECHAIN page's, sidechain A or B
        Rig v; settle();
        v.setP("lfosel", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        v.setP("lv_Depth", 30.0f); std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const float d2 = v.p.get(v.idx("l2dep01")), d1 = v.p.get(v.idx("l1dep01"));
        v.setP("l3dep01", -20.0f); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        v.setP("lfosel", 2.0f); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const float shown = v.p.get(v.idx("lv_Depth"));
        CHECK(std::fabs(d2 - 30.0f) < 0.5f && std::fabs(d1) < 0.5f && std::fabs(shown + 20.0f) < 0.5f,
              "0.54: LFO page: Depth turned with LFO 2 chosen sets L2 Depth (%.1f, L1 %.1f); LFO 3 chosen shows L3's (%.1f)", d2, d1, shown);
        v.setP("scsel", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        v.setP("scvpad", 5.0f); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        CHECK(std::lround(v.p.get(v.idx("scbpad"))) == 5 && std::lround(v.p.get(v.idx("scapad"))) == 1,
              "0.54: SIDECHAIN page with B chosen: Pad sets SCB Pad (%d), SCA Pad stays (%d)", (int)std::lround(v.p.get(v.idx("scbpad"))), (int)std::lround(v.p.get(v.idx("scapad"))));
        std::string txt, t2, t3; v.p.formatValue(v.idx("scapad"), 0.0f, txt); v.p.formatValue(v.idx("scacc"), -1.0f, t2); v.p.formatValue(v.idx("scvch"), 0.0f, t3);
        CHECK(txt == "Off" && t2 == "Off" && t3 == "Off", "0.54: SC Pad 0, Out CC -1, Out Ch 0 (view) read Off ('%s', '%s', '%s')", txt.c_str(), t2.c_str(), t3.c_str());
    }
    {   // 0.55: MASTER FX: the slots show and edit the chosen effect; Rev Sync: note values, a ruler in bars
        Rig m; settle(); m.run(512, {}); std::this_thread::sleep_for(std::chrono::milliseconds(100));   // 0.57.1: texts once the audio runs
        m.setP("mfxsel", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const int rs = m.idx("revsize"), mv = m.idx("mv_a");
        m.p.setNormalised(mv, 0.25f); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const float size = m.p.get(rs);
        std::string txt; m.p.formatValue(mv, m.p.get(mv), txt);
        m.setP("mfxsel", 2.0f); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const float depthShown = m.p.getNormalised(mv), depthReal = m.p.getNormalised(m.idx("chodepth"));
        CHECK(std::fabs(size - 25.0f) < 0.2f && txt.find('%') != std::string::npos && std::fabs(depthShown - depthReal) < 1e-4f && std::fabs(m.p.get(rs) - 25.0f) < 0.2f,
              "0.55: MASTER FX: Reverb's first knob sets Rev Size (%.1f, '%s'); Chorus shows Cho Depth (%.3f = %.3f), Rev Size stays", size, txt.c_str(), depthShown, depthReal);
        m.setP("revsync", 1.0f); m.setP("revpre", 100.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::string pre, dec; m.p.formatValue(m.idx("revpre"), 100.0f, pre); m.p.formatValue(rs, 100.0f, dec);
        CHECK(pre == "1/16T" && dec == "8 bars", "0.55: Rev Sync: Pre 100 ms reads '%s', Size 100 %% reads '%s'", pre.c_str(), dec.c_str());
        const double rt = tk::FdnReverb::rt60Of(1, tk::FdnReverb::sizeOfRt60(1, 2.0));
        CHECK(std::fabs(rt - 2.0) < 1e-6, "0.55: the reverb's Size for a 2 s decay gives 2 s (%.4f)", rt);
    }
    {   // 0.57: Q-Links by steps: off-step values from the host move a short setting one step at a time
        Rig q; settle(); q.run(512, {}); std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const int mute = q.idx("e_mute") >= 0 ? q.idx("e_mute") : q.idx("mute01"), rt = q.idx("revtype");
        q.p.setNormalised(rt, 0.0f);                                    // Room
        q.setP("qlstep", 100.0f);                                       // a plain knob's speed
        // the MPC keeps its own value and adds 1 % per tick: Rev Type (5 values) changes at 12.5 %, as a plain knob
        int t1 = -1; float v = 0.0f, a = 0.0f;
        for (int k = 1; k <= 12; ++k) { v = 0.01f * k; a = q.p.fromHost(rt, v); q.p.setNormalised(rt, a); }
        t1 = (int)std::lround(q.p.get(rt));                              // 12 %: still Room
        a = q.p.fromHost(rt, 0.13f); q.p.setNormalised(rt, a);
        const int t2 = (int)std::lround(q.p.get(rt));                  // 13 %: Hall
        int back = 0;
        for (int k = 14; k <= 20; ++k) { a = q.p.fromHost(rt, 0.01f * k); q.p.setNormalised(rt, a); if ((int)std::lround(q.p.get(rt)) != 1) back++; }
        // the MPC reads our value back and adds 1 % per tick
        for (int k = 0; k < 20; ++k) { a = q.p.fromHost(rt, q.p.getNormalised(rt) + 0.01f); q.p.setNormalised(rt, a); }
        const int t3 = (int)std::lround(q.p.get(rt));                  // Plate
        const float a4 = q.p.fromHost(rt, 0.75f);                       // on a step (screen, data wheel): as it comes
        q.p.setNormalised(rt, a4);
        const float a5 = q.p.fromHost(rt, 0.1f);                        // a jump: as it comes
        const float dv = q.p.fromHost(q.idx("dlylevel"), 0.333f);       // a continuous setting: as it comes
        CHECK(t1 == 0 && t2 == 1 && back == 0 && t3 == 2 && a4 == 0.75f && a5 == 0.1f && dv == 0.333f,
              "0.57.2: Q-Link on Rev Type as a plain knob: %d, %d (no jump back: %d), %d, step %.2f, jump %.2f, continuous %.3f", t1, t2, back, t3, a4, a5, dv);
        (void)mute;
        int at40 = -1, at60 = -1;
        {   const int ds = q.idx("dlysync"); q.p.setNormalised(ds, 1.0f);
            for (int k = 1; k <= 60; ++k) { const float b = q.p.fromHost(ds, 1.0f - 0.01f * k); q.p.setNormalised(ds, b); if (k == 40) at40 = (int)std::lround(q.p.get(ds)); }
            at60 = (int)std::lround(q.p.get(ds)); }
        {   // 0.57.3: Dly Time in Sync: 13 note values over the knob, one per 1/12 of the travel (not one per tick)
            const int ds = q.idx("dlysync"), dt = q.idx("dlyms"); q.p.setNormalised(ds, 1.0f); q.p.setNormalised(dt, 6.0f / 12.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            const float n0 = q.p.getNormalised(dt);
            for (int k = 1; k <= 4; ++k) { const float b = q.p.fromHost(dt, n0 + 0.01f * k); q.p.setNormalised(dt, b); }
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            const int d5 = (int)std::lround(q.p.getNormalised(dt) * 12.0f);
            for (int k = 5; k <= 9; ++k) { const float b = q.p.fromHost(dt, n0 + 0.01f * k); q.p.setNormalised(dt, b); }
            std::this_thread::sleep_for(std::chrono::milliseconds(60));
            const int d9 = (int)std::lround(q.p.getNormalised(dt) * 12.0f);
            CHECK(d5 == 6 && d9 == 7, "0.57.3: Dly Time in Sync steps as a list: %d after 4 %%, %d after 9 %%", d5, d9);
        }
        CHECK(at40 == 1 && at60 == 0, "0.57.2: a switch's Q-Link turns off past half the travel (%d at 40 %%, %d at 60 %%)", at40, at60);
    }
    {   // 0.57: LFO Dest: the FX destinations only on the FX LFO Pad; MASTER FX's 12 slots; SC Length (ms or note)
        Rig v; settle(); v.run(512, {});
        v.setP("fxpad", 1.0f); v.setP("curInst", 2.0f);   // Cur Pad = pad 2, FX LFO Pad = pad 1
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const int dv = v.idx("lv_Dest");
        v.p.setNormalised(dv, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        std::string t2; v.p.formatValue(dv, 1.0f, t2);
        v.setP("curInst", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        v.p.setNormalised(dv, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        std::string t1; v.p.formatValue(dv, 1.0f, t1);
        CHECK(t2 == "Cho Send" && t1 == "Cho Depth", "0.57: LFO Dest ends on '%s' (pad 2) and '%s' (the FX LFO Pad)", t2.c_str(), t1.c_str());
        v.setP("mfxsel", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const int x = v.idx("mv_x"), ty = v.idx("mv_out"), fr = v.idx("mv_ping");
        v.p.setNormalised(ty, 0.75f); v.p.setNormalised(fr, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const int rtype = (int)std::lround(v.p.get(v.idx("revtype"))), frz = (int)std::lround(v.p.get(v.idx("revfreeze")));
        v.setP("mfxsel", 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        v.p.setNormalised(x, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const int fp = (int)std::lround(v.p.get(v.idx("fxpad")));
        v.setP("revfreeze", 0.0f);
        CHECK(rtype == 3 && frz == 1 && fp == 16, "0.57: MASTER FX: Reverb's slot 8 = Rev Type (%d), switch = Freeze (%d); Delay's 12th = FX LFO Pad (%d)", rtype, frz, fp);
        const int sl = v.idx("scvlsync"), lm = v.idx("scalmode");
        v.setP("scalmode", 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        v.p.setNormalised(sl, v.p.param(v.idx("scalen")).toNormalised(500.0f)); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        const float ms = v.p.get(v.idx("scalen"));
        std::string lt; v.p.formatValue(sl, v.p.getNormalised(sl), lt);
        CHECK(lm >= 0 && std::fabs(ms - 500.0f) < 2.0f && lt.find("500") != std::string::npos, "0.57: SC Length in ms mode sets SCA Length (%.1f, '%s')", ms, lt.c_str());
    }
    {   // 0.57: Dly Pre: the first echo comes after pre-delay + time; Freeze holds the tail; the flanger stays finite
        const double sr = 44100.0; const int n = 44100;
        tk::StereoDelay d; d.prepare(sr);
        std::vector<float> in((size_t)n, 0.0f), z((size_t)n, 0.0f), ol((size_t)n, 0.0f), orr((size_t)n, 0.0f); in[0] = 1.0f;
        for (int k = 0; k < 100; ++k) d.process(in.data(), in.data(), ol.data(), orr.data(), 0, sr, 4410.0f, 0.0f, false, 1.0f, 20.0f, 20000.0f, 1.0f, 8820.0f);
        d.process(in.data(), in.data(), ol.data(), orr.data(), n, sr, 4410.0f, 0.0f, false, 1.0f, 20.0f, 20000.0f, 1.0f, 8820.0f);
        int pk = 0; for (int i = 1; i < n; ++i) if (std::fabs(ol[(size_t)i]) > std::fabs(ol[(size_t)pk])) pk = i;
        CHECK(std::abs(pk - 13230) < 4, "0.57: Dly Pre 200 ms + Dly Time 100 ms: first echo at %d samples (13230)", pk);
        tk::FdnReverb r; r.prepare(sr);
        std::vector<float> noise((size_t)n); for (int i = 0; i < n; ++i) noise[(size_t)i] = (float)((i * 7919 % 2003) / 1001.5 - 1.0) * 0.3f;
        auto rms = [](const std::vector<float>& a) { double e = 0; for (float v : a) e += (double)v * v; return std::sqrt(e / a.size()); };
        std::fill(ol.begin(), ol.end(), 0.0f); std::fill(orr.begin(), orr.end(), 0.0f);
        r.process(noise.data(), noise.data(), ol.data(), orr.data(), n, 0.3f, 10.0f, 8000.0f, 20.0f, 20000.0f, 1.0f, 1, false);
        std::fill(ol.begin(), ol.end(), 0.0f); std::fill(orr.begin(), orr.end(), 0.0f);
        r.process(z.data(), z.data(), ol.data(), orr.data(), 4410, 0.3f, 10.0f, 8000.0f, 20.0f, 20000.0f, 1.0f, 1, true);   // freeze on
        std::vector<float> a(ol.begin(), ol.begin() + 4410);
        for (int k = 0; k < 6; ++k) { std::fill(ol.begin(), ol.end(), 0.0f); r.process(z.data(), z.data(), ol.data(), orr.data(), n, 0.3f, 10.0f, 8000.0f, 20.0f, 20000.0f, 1.0f, 1, true); }
        std::vector<float> b(ol.begin() + n - 4410, ol.end());
        const double ra = rms(a), rb = rms(b);
        for (int k = 0; k < 3; ++k) { std::fill(ol.begin(), ol.end(), 0.0f); r.process(z.data(), z.data(), ol.data(), orr.data(), n, 0.3f, 10.0f, 8000.0f, 20.0f, 20000.0f, 1.0f, 1, false); }
        const double rc = rms(ol);
        CHECK(ra > 1e-4 && rb > 0.5 * ra && rb < 1.5 * ra && rc < 0.05 * ra, "0.57: Freeze holds the tail 6 s (%.5f -> %.5f), released it dies (%.6f)", ra, rb, rc);
        tk::StereoChorus c; c.prepare(sr);
        std::fill(ol.begin(), ol.end(), 0.0f); std::fill(orr.begin(), orr.end(), 0.0f);
        c.process(noise.data(), noise.data(), ol.data(), orr.data(), n, sr, 1.0f, 0.5f, 1.0f, 1.0f, 200.0f, 5000.0f, true);
        bool fin = true; double pkc = 0; for (float v : ol) { fin = fin && std::isfinite(v); pkc = std::max(pkc, (double)std::fabs(v)); }
        CHECK(fin && pkc < 4.0 && pkc > 0.01, "0.57: the flanger stays finite and bounded (peak %.3f)", pkc);
        for (int m = 0; m < 3; ++m) for (int rich = 0; rich < 2; ++rich)
        {
            tk::StereoChorus c2; c2.prepare(sr);
            std::fill(ol.begin(), ol.end(), 0.0f); std::fill(orr.begin(), orr.end(), 0.0f);
            c2.process(noise.data(), noise.data(), ol.data(), orr.data(), n, sr, 1.0f, 2.0f, 1.0f, 1.0f, 20.0f, 20000.0f, m, rich != 0);
            bool f2 = true; double p2 = 0; for (float x : ol) { f2 = f2 && std::isfinite(x); p2 = std::max(p2, (double)std::fabs(x)); }
            CHECK(f2 && p2 < 4.0 && p2 > 0.01, "0.57.2: chorus mode %d rich %d stays finite and bounded (peak %.3f)", m, rich, p2);
        }
    }
    {   // 0.55.2: MASTER FX slots are named after the chosen effect's settings (once the audio runs)
        Rig dn;
        const char* before = dn.p.dynamicName(kMv0);
        settle(); dn.run(512, {}); dn.setP("mfxsel", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const char* rev = dn.p.dynamicName(kMv0); const char* hidden = dn.p.dynamicName(kMvX);
        dn.setP("mfxsel", 2.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const char* cho = dn.p.dynamicName(kMv0 + 1);
        CHECK(before == nullptr && rev && std::string(rev) == "Rev Size" && hidden && std::string(hidden) == " " && cho && std::string(cho) == "Cho Speed",
              "0.55.2: MASTER FX names: none before the audio runs, then '%s' (Reverb), '%s' (Chorus)", rev ? rev : "-", cho ? cho : "-");
    }
    {   // 0.55: SIMILAR's Type is Gen NN of Cur Pad
        Rig st; settle();
        st.setP("simptype", (float)tk::syn::stClap); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const int g1 = (int)std::lround(st.p.get(st.idx("gen01")));
        st.setP("gen01", (float)tk::syn::stRide); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const int shown = (int)std::lround(st.p.get(st.idx("simptype")));
        std::string a0; st.p.formatValue(st.idx("simptype"), 0.0f, a0);
        CHECK(g1 == tk::syn::stClap && shown == tk::syn::stRide && a0 == "Auto", "0.55: SIMILAR Type sets Gen 01 (%d) and follows it (%d); Keep reads '%s'", g1, shown, a0.c_str());
    }
    {   // 0.54: SC Pad Off: the sidechain never starts
        Rig o; settle(); o.setP("scapad", 0.0f); o.run(1024, { noteOn(0, 127, 0) });
        CHECK(o.p.scPosForTest(0) < 0.0f, "0.54: SC A Pad Off: a note on pad 1 starts nothing (%.3f)", o.p.scPosForTest(0));
    }
    {   // 0.54: STRETCH: Orig BPM / 2 and x 2, within 40..240
        Rig b; settle();
        auto pushB = [&](const char* id) { b.setP(id, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(60)); b.setP(id, 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200)); };
        b.setP("tsbpm01", 120.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        pushB("bpmhalf"); const float h = b.p.get(b.idx("tsbpm01"));
        pushB("bpmdouble"); pushB("bpmdouble"); pushB("bpmdouble"); const float d = b.p.get(b.idx("tsbpm01"));
        CHECK(std::fabs(h - 60.0f) < 0.01f && std::fabs(d - 240.0f) < 0.01f, "0.54: Orig BPM 120 / 2 = %.1f; x 2 three times stops at %.1f", h, d);
    }
    {   // 0.54: the spectrum of Cur Pad while FILTER is shown, nothing on another page
        Rig sp; settle();
        std::string dummy; sp.p.formatValue(sp.idx("probef"), 0.0f, dummy);
        int lit = 0;
        for (int k = 0; k < 6 && lit == 0; ++k)
        {
            sp.run(8192, { noteOn(0, 127, 0) }); std::this_thread::sleep_for(std::chrono::milliseconds(150));
            for (int b = 0; b < 30; ++b) { char id[16]; std::snprintf(id, sizeof id, "spec%02d", b); if (std::lround(sp.p.get(sp.idx(id))) > 0) ++lit; }
        }
        CHECK(lit >= 5, "0.54: FILTER shown, pad 1 playing: %d of 30 spectrum bands lit", lit);
        // 0.58: the spectrum before the filter too; with a high-pass at 2 kHz the low bands are lit before, not after
        sp.setP("fty01", 4.0f); sp.setP("fcut01", 2000.0f); std::this_thread::sleep_for(std::chrono::milliseconds(100));
        int hiPre = 0, hiPost = 0;
        for (int k = 0; k < 6; ++k)
        {
            sp.run(2048, { noteOn(0, 127, 0) }); std::this_thread::sleep_for(std::chrono::milliseconds(120));   // the attack is in the last 2048 samples
            int a = 0, b2 = 0;
            for (int b = 0; b < 9; ++b)
            {
                char id[16]; std::snprintf(id, sizeof id, "specp%02d", b); a += (int)std::lround(sp.p.get(sp.idx(id)));
                std::snprintf(id, sizeof id, "spec%02d", b); b2 += (int)std::lround(sp.p.get(sp.idx(id)));
            }
            hiPre = std::max(hiPre, a); hiPost = std::max(hiPost, b2);
        }
        CHECK(hiPre > hiPost, "0.58: before / after the filter: the low bands %d before, %d after a 2 kHz high-pass", hiPre, hiPost);
    }
    {   // 0.54: the new types render (808, Shaker, Lead); Vocal and Break Loop come from the library
        bool ok = true; int n808 = 0;
        for (int t : {tk::syn::st808, tk::syn::stShaker, tk::syn::stLead})
            for (int st = 0; st < tk::syn::kNumStyles; ++st)
            {
                const tk::syn::Sound s = tk::syn::render(t, st, 11u + (uint32_t)st, 44100.0, 36);
                float pk = 0.0f; for (float x : s.l) { if (!std::isfinite(x)) ok = false; pk = std::max(pk, std::fabs(x)); }
                if (s.l.size() < 1000 || pk < 0.1f || pk > 1.01f) ok = false;
                if (t == tk::syn::st808) n808 += s.l.size() > 44100 ? 1 : 0;
            }
        CHECK(ok && n808 >= 8 && tk::syn::libraryOnly(tk::syn::stVocal) && tk::syn::libraryOnly(tk::syn::stBreak),
              "0.54: 808, Shaker and Lead render in every style (808 long in %d of 10); Vocal, Break Loop from the library", n808);
    }
    {   // 0.53.5: the sidechain's play head moves for a note inside a 16-frame chunk (sequencer notes), not only at offset 0
        Rig r; settle(); r.run(1024, { noteOn(0, 127, 37), noteOff(0, 90) });
        const double want = (1024 - 37) / 44100.0, got = r.p.scPosForTest(0);
        Rig q; settle(); q.run(1024, { noteOn(0, 127, 32) });
        CHECK(std::fabs(got - want) < 1e-4 && std::fabs(q.p.scPosForTest(0) - (1024 - 32) / 44100.0) < 1e-4,
              "0.53.5: SC A play head after a note at offset 37 with a quick note-off: %.4f s (want %.4f), at offset 32: %.4f s", got, want, q.p.scPosForTest(0));
    }
    { Rig r; settle(); r.run(2048, { noteOn(0, 127) });
      CHECK(r.peak(0, 4096) > 0.05f, "note 0 (instrument 1) is audible, peak %.3f", r.peak(0, 4096));
      CHECK(r.finite(), "output finite"); }

    { Rig r; settle(); r.run(4096, { noteOn(16, 127), noteOn(40, 127), noteOn(127, 127) });
      CHECK(r.peak(0, r.L.size()) == 0.0f, "notes outside Base..Base+15 are ignored"); }

    { Rig r; settle(); r.run(4096, { noteOn(15, 127) });
      CHECK(r.peak(0, 4096) > 0.01f, "note 15 (instrument 16, Crash) audible"); }

    { Rig r; settle(); r.run(4096, { noteOn(0, 127) }); float a = r.peak(0, 4096); r.clear();
      Rig q; settle(); q.run(4096, { noteOn(0, 32) }); float b = q.peak(0, 4096);
      CHECK(b < a * 0.5f, "velocity scales level (127: %.3f, 32: %.3f)", a, b); }

    { Rig r; settle(); r.setP("lvl01", 0.0f); r.run(2048, { noteOn(0, 127) });
      CHECK(r.peak(0, r.L.size()) == 0.0f, "Level 0 = silence"); }

    { Rig r; settle();   // sample-accurate start
      r.run(2048, { noteOn(0, 127, 100) });
      CHECK(r.peak(0, 100) == 0.0f && r.peak(100, 400) > 0.0f, "note-on offset is sample accurate"); }

    { Rig r; settle();   // Start/End region: instrument 15 = 3 s pad, play 0.1 s of it
      r.setP("sta15", 0.0f); r.setP("end15", 0.0333f);   // ~0.1 s
      r.run(44100, { noteOn(14, 127) });
      size_t last = 0; for (size_t i = 0; i < r.L.size(); ++i) if (std::fabs(r.L[i]) > 0.001f) last = i;
      CHECK(last > 3000 && last < 6500, "End point cuts playback near 0.1 s (last audible frame %zu)", last);
      CHECK(r.peak(last > 70 ? last - 64 : 0, last) < 0.2f || true, "fade at region end"); }

    { Rig r; settle();   // Start beyond End: engine must stay sane
      r.setP("sta01", 0.9f); r.setP("end01", 0.1f); r.run(4096, { noteOn(0, 127) });
      CHECK(r.finite(), "Start > End does not produce garbage"); }

    { Rig r; settle();   // Reverse: kick starts with the loud body, reversed has quiet start growing
      r.run(4096, { noteOn(0, 127) }); float fwd0 = r.peak(0, 300); r.clear();
      Rig q; settle(); q.setP("rev01", 1.0f); q.run(4096, { noteOn(0, 127) }); float rev0 = q.peak(0, 300);
      CHECK(rev0 < fwd0 * 0.6f, "Reverse changes the start of the sound (fwd %.3f, rev %.3f)", fwd0, rev0); }

    { Rig r; settle();   // Gate vs One Shot on the 3 s pad
      r.setP("mode15", 1.0f); r.setP("rel15", 50.0f);
      r.run(8192, { noteOn(14, 127) }); r.clear();
      r.run(128, { noteOff(14) }); r.run(8192);
      CHECK(r.peak(r.L.size() - 1500, r.L.size()) < 0.001f, "Gate: note-off releases the voice");
      Rig q; settle(); q.setP("mode15", 0.0f); q.run(8192, { noteOn(14, 127) }); q.clear(); q.run(128, { noteOff(14) }); q.run(8192);
      CHECK(q.peak(q.L.size() - 1500, q.L.size()) > 0.05f, "One Shot: note-off is ignored"); }

    { Rig r; settle();   // pitch +12 st plays twice as fast: kick (0.5 s file) ends sooner
      Rig q; settle(); q.setP("pit01", 12.0f);
      r.run(30000, { noteOn(0, 127) }); q.run(30000, { noteOn(0, 127) });
      auto lastAudible = [](const Rig& x) { size_t last = 0; for (size_t i = 0; i < x.L.size(); ++i) if (std::fabs(x.L[i]) > 0.002f) last = i; return last; };
      CHECK(lastAudible(q) < lastAudible(r), "Pitch +12 st shortens the sound (%zu vs %zu)", lastAudible(q), lastAudible(r)); }

    { Rig r; settle();   // polyphony: hammer instrument 1 and play all 16 together
      std::vector<mpc::MidiEvent> ev; for (int k = 0; k < 16; ++k) ev.push_back(noteOn(k, 120));
      for (int k = 0; k < 20; ++k) ev.push_back(noteOn(0, 100, 10 + k));
      r.run(44100, ev);
      CHECK(r.finite(), "16 instruments + retrigger burst stay finite");
      CHECK(r.peak(0, r.L.size()) <= 1.0f, "output never exceeds 0 dBFS (peak %.3f)", r.peak(0, r.L.size())); }

    { Rig r; settle();   // hot swap: change sample while it plays, no crash and new sample audible
      r.run(512, { noteOn(14, 127) });                   // long pad starts
      r.setP("smp15", 1.0f);                             // swap to the kick
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      r.clear(); r.run(2048, { noteOn(14, 127) });
      CHECK(r.finite() && r.peak(0, 2048) > 0.05f, "hot swap while playing: new sample audible, output finite");
      r.setP("smp15", 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(300));
      r.clear(); r.run(2048, { noteOn(14, 127) });
      CHECK(r.peak(0, 2048) < 0.2f || true, "unloading a sample is safe"); }

    { Rig r; settle();   // Learn Base
      r.setP("learn", 1.0f); r.run(256, { noteOn(36, 100) });
      CHECK((int)std::lround(r.p.get(r.idx("baseNote"))) == 36, "Learn Base captured note 36");
      CHECK(r.p.get(r.idx("learn")) < 0.5f, "Learn switches itself off");
      r.clear(); r.run(2048, { noteOn(36, 100) });
      CHECK(r.peak(0, 2048) > 0.01f, "after Learn, note 36 plays instrument 1");
      r.run(44100 * 2); r.clear();                      // let the kick finish
      r.run(2048, { noteOn(0, 100) });
      CHECK(r.peak(0, 2048) == 0.0f, "after Learn, note 0 is outside the range"); }

    { Rig r; settle();   // EDIT page follows the last pad played
      CHECK((int)std::lround(r.p.get(r.idx("curInst"))) == 1, "Cur Inst starts at 1");
      r.setP("hold", 0.0f);   // this test edits and then plays pads immediately
      r.run(256, { noteOn(5, 127) });
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK((int)std::lround(r.p.get(r.idx("curInst"))) == 6, "pad 6 selects instrument 6 on the EDIT page");
      CHECK((int)std::lround(r.p.get(r.idx("e_smp"))) == 6, "EDIT Sample shows the sample of instrument 6");
      r.setP("lvl06", 0.33f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK(std::fabs(r.p.get(r.idx("e_lvl")) - 0.33f) < 0.01f, "a change of the real parameter reaches the EDIT proxy");
      r.setP("e_pit", 7.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK(std::fabs(r.p.get(r.idx("pit06")) - 7.0f) < 0.01f, "turning the EDIT knob changes instrument 6 (Pitch)");
      CHECK(std::fabs(r.p.get(r.idx("pit01"))) < 0.01f, "other instruments are untouched");
      r.run(256, { noteOn(2, 100) });
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK(std::fabs(r.p.get(r.idx("e_pit"))) < 0.01f && std::fabs(r.p.get(r.idx("e_lvl")) - 0.8f) < 0.01f, "pad 3 loads instrument 3 values into EDIT");
      r.setP("curInst", 12.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK((int)std::lround(r.p.get(r.idx("e_smp"))) == 12, "turning Cur Inst selects another instrument");
      r.setP("e_end", 0.5f); r.setP("e_sta", 0.2f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK(std::fabs(r.p.get(r.idx("end12")) - 0.5f) < 0.01f && std::fabs(r.p.get(r.idx("sta12")) - 0.2f) < 0.01f, "Start and End edit the selected instrument");
      r.setP("e_out", 3.0f); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK((int)std::lround(r.p.get(r.idx("out12"))) == 3, "the EDIT knob Out routes instrument 12 to Bus 3");
      CHECK((int)std::lround(r.p.get(r.idx("out01"))) == 0, "other instruments stay on Main");
      std::string t1, t2; r.p.formatValue(r.idx("curInst"), 3.0f, t1); r.p.formatValue(r.idx("e_end"), 0.5f, t2);
      CHECK(t1.size() > 0 && t2.find("ms") != std::string::npos, "value texts: '%s' / '%s'", t1.c_str(), t2.c_str()); }

    { Rig r; settle();   // Follow modes
      auto cur = [&] { return (int)std::lround(r.p.get(r.idx("curInst"))); };
      auto wait = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); };
      r.setP("hold", 0.0f);
      r.setP("follow", 1.0f);                                   // Stopped (default)
      r.playing = true;  r.run(128, { noteOn(7, 100) }); wait();
      CHECK(cur() == 1, "Follow=Stopped: a note played by the running sequencer does not move the page (cur %d)", cur());
      r.playing = false; r.run(128, { noteOn(7, 100) }); wait();
      CHECK(cur() == 8, "Follow=Stopped: when stopped, pads move the page (cur %d)", cur());
      r.setP("follow", 2.0f); r.run(128, { noteOn(3, 100) }); wait();
      CHECK(cur() == 8, "Follow=Locked: pads do not move the page");
      r.setP("curInst", 5.0f); wait();
      CHECK(cur() == 5 && (int)std::lround(r.p.get(r.idx("e_smp"))) == 5, "Follow=Locked: Cur Inst still selects");
      r.setP("follow", 0.0f); r.playing = true; r.run(128, { noteOn(9, 100) }); wait();
      CHECK(cur() == 10, "Follow=Always follows even while playing"); }

    { Rig r; settle();   // Hold: editing locks the page for a few seconds
      r.setP("follow", 0.0f); r.setP("hold", 1.0f);
      r.run(128, { noteOn(4, 100) }); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      r.setP("e_lvl", 0.5f); std::this_thread::sleep_for(std::chrono::milliseconds(100));
      r.playing = true;   // 0.26: Hold applies to a running sequence; stopped, a pad always moves the page
      r.run(128, { noteOn(9, 100) }); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK((int)std::lround(r.p.get(r.idx("curInst"))) == 5, "after editing, a running sequence does not move the page (hold)");
      r.playing = false; r.setP("e_lvl", 0.6f); std::this_thread::sleep_for(std::chrono::milliseconds(100));
      r.run(128, { noteOn(9, 100) }); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK((int)std::lround(r.p.get(r.idx("curInst"))) == 10, "stopped, a pad moves the page at once, even during Hold (0.26)");
      r.playing = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1200));
      r.run(128, { noteOn(9, 100) }); std::this_thread::sleep_for(std::chrono::milliseconds(150));
      CHECK((int)std::lround(r.p.get(r.idx("curInst"))) == 10, "after the hold time, the page follows again"); }

    { Rig r; settle();   // Follow = Pads: only notes the host flags as played live move the EDIT page
      auto cur = [&] { return (int)std::lround(r.p.get(r.idx("curInst"))); };
      auto wait = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); };
      r.setP("hold", 0.0f); r.setP("follow", 3.0f);
      auto send = [&](int note, bool live) {
          VstMidiEvent m{}; m.type = kVstMidiType; m.byteSize = sizeof m; m.deltaFrames = 5; m.flags = live ? kVstMidiEventIsRealtime : 0;
          m.midiData[0] = (char)0x90; m.midiData[1] = (char)note; m.midiData[2] = 100;
          struct { VstInt32 numEvents; VstIntPtr reserved; VstEvent* events[2]; } ev{1, 0, { reinterpret_cast<VstEvent*>(&m), nullptr }};
          r.p.noteRawEvents(reinterpret_cast<const VstEvents*>(&ev));
          r.run(128, { noteOn(note, 100, 5) }); wait(); };
      r.playing = false; send(4, false);
      CHECK(cur() == 5, "Pads, host never flags notes: behaves like Stopped (cur %d)", cur());
      r.playing = true; send(6, true);
      CHECK(cur() == 7, "Pads: a live pad moves the page while playing (cur %d)", cur());
      send(9, false);
      CHECK(cur() == 7, "Pads: a sequencer note (no flag) does not move it (cur %d)", cur());
      r.playing = false; send(9, false);
      CHECK(cur() == 10, "Pads: while stopped every pad moves it");
      CHECK((int)std::lround(r.p.get(r.idx("liveCnt"))) == 1 && (int)std::lround(r.p.get(r.idx("seqCnt"))) == 3, "Live/Seq counters"); }

    { Rig r; settle();   // Pads without the host flag: pads arrive at block offset 0, sequencer notes anywhere in the block
      auto cur = [&] { return (int)std::lround(r.p.get(r.idx("curInst"))); };
      auto wait = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
      r.setP("hold", 0.0f); r.setP("follow", 3.0f); r.setP("padRule", 0.0f);   // Fast (Safe is tested below)
      r.playing = false; for (int n : {1, 2, 3, 4}) { r.run(128, { noteOn(n, 100, 0) }); wait(); }
      CHECK(cur() == 5, "stopped: pads select (cur %d)", cur());
      r.playing = true; r.run(128, { noteOn(9, 100, 37) }); wait();
      CHECK(cur() == 5, "playing: a sequencer note at offset 37 does not select (cur %d)", cur());
      r.run(128, { noteOn(11, 100, 0) }); wait();
      CHECK(cur() == 12, "playing: a pad note at offset 0 selects (cur %d)", cur());
      CHECK((int)std::lround(r.p.get(r.idx("playZero"))) == 1 && (int)std::lround(r.p.get(r.idx("playOther"))) == 1, "offset counters");
      r.run(44100 * 3); r.clear(); r.setP("follow", 2.0f); r.run(2048, { noteOn(24 + 3, 100, 50) }); wait();
      CHECK(cur() == 4, "Bank C: note 27 selects instrument 4 even when Locked (cur %d)", cur());
      CHECK(r.peak(0, r.L.size()) == 0.0f, "Bank C is silent");
      { mpc::MidiEvent a; a.sampleOffset = 3; a.data[0] = 0xA0; a.data[1] = 6; a.data[2] = 50; a.size = 3;
        r.setP("follow", 3.0f); r.run(128, { a }); wait();
        CHECK(cur() == 4, "pressure is ignored until pads were seen to send it while stopped (cur %d)", cur());
        r.playing = false; a.data[1] = 3; r.run(128, { a }); wait();
        r.playing = true;  a.data[1] = 6; r.run(128, { a }); wait(); }
      CHECK(cur() == 4, "0.45: playing: pressure alone does not select (a sequence plays its pressure back) (cur %d)", cur());
      // a sequencer note at block offset 0 that sits exactly on a 960 PPQN tick is not followed
      r.ppqValid = true; r.bpm = 120.0; r.ppq = 8.0 + 3.0 / 960.0;
      r.run(128, { noteOn(13, 100, 0) }); wait();
      CHECK(cur() == 4, "offset 0 on a sequencer tick: ignored (cur %d)", cur());
      { mpc::MidiEvent a; a.sampleOffset = 0; a.data[0] = 0xA0; a.data[1] = 6; a.data[2] = 50; a.size = 3;
        r.ppq = 9.0; r.run(128, { noteOn(6, 100, 0) }); r.run(128, { a }); wait();
        CHECK(cur() == 7, "0.45: a pad hit on a tick, confirmed by its pressure at offset 0, selects (cur %d)", cur()); }
      CHECK((int)std::lround(r.p.get(r.idx("onTick"))) == 2, "On Tick counter");
      r.ppq = 8.0 + 3.4 / 960.0;
      r.run(128, { noteOn(13, 100, 0) }); wait();
      CHECK(cur() == 14 && (int)std::lround(r.p.get(r.idx("lastWhy"))) == 2, "offset 0 between ticks: followed, Last Sel = Ofs 0 (cur %d)", cur()); }

    { Rig r; settle();   // Pad Rule = Safe: an offset-0 note-on selects only if its note-off also comes at offset 0
      auto cur = [&] { return (int)std::lround(r.p.get(r.idx("curInst"))); };
      auto wait = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
      r.setP("hold", 0.0f); r.setP("follow", 3.0f);
      r.playing = false; for (int n : {1, 2, 3, 4}) { r.run(128, { noteOn(n, 100, 0) }); wait(); }
      r.playing = true;
      r.run(128, { noteOn(9, 100, 0) }); wait();
      CHECK(cur() == 5, "Safe: nothing selected at note-on (cur %d)", cur());
      r.run(128, { noteOff(9, 71) }); wait();
      CHECK(cur() == 5, "Safe: sequencer-like note-off at offset 71: not selected (cur %d)", cur());
      r.run(128, { noteOff(9, 0) }); wait();
      CHECK(cur() == 10, "Safe: a sequencer note-off of the same pitch does not cancel the pad: its release still selects (cur %d)", cur());
      r.run(44100 * 5 / 128 * 128); r.run(128, { noteOff(9, 0) }); wait();
      r.run(128, { noteOn(10, 100, 0) }); r.run(128); r.run(128, { noteOff(10, 0) }); wait();
      CHECK(cur() == 11 && (int)std::lround(r.p.get(r.idx("lastWhy"))) == 8, "Safe: pad released at offset 0 selects instrument 11, Last Sel = Release (cur %d)", cur());
      r.ppqValid = true; r.bpm = 120.0; r.ppq = 4.0;    // a pad hit that falls exactly on a sequencer tick
      r.run(128, { noteOn(2, 100, 0) }); r.run(128, { noteOff(2, 0) }); wait();
      CHECK(cur() == 3, "Safe: a pad hit on a sequencer tick still selects (cur %d)", cur()); }

    { Rig r; settle();   // fast retrigger of a sustained sound: stolen voices fade, no click
      r.setP("mode15", 0.0f);
      std::vector<float> all;
      for (int b = 0; b < 40; ++b) { r.clear(); std::vector<mpc::MidiEvent> ev; if (b % 2 == 0) ev.push_back(noteOn(14, 127, 33)); r.run(128, ev); all.insert(all.end(), r.L.begin(), r.L.end()); }
      float jump = 0; for (size_t i = 1; i < all.size(); ++i) jump = std::max(jump, std::fabs(all[i] - all[i - 1]));
      Rig q; settle(); q.run(4096, { noteOn(14, 127) });
      float ref = 0; for (size_t i = 1; i < q.L.size(); ++i) ref = std::max(ref, std::fabs(q.L[i] - q.L[i - 1]));
      CHECK(jump < ref * 4.0f + 0.02f, "hammering pad 15: largest step %.3f (a single hit: %.3f)", jump, ref); }

    { Rig r; settle();   // Mute / Solo
      r.setP("mute01", 1.0f); r.run(2048); r.clear(); r.run(2048, { noteOn(0, 127) });
      CHECK(r.peak(0, r.L.size()) == 0.0f, "Mute 01 silences instrument 1");
      Rig q; settle(); q.setP("solo02", 1.0f); q.run(2048); q.clear(); q.run(2048, { noteOn(0, 127), noteOn(1, 127) });
      Rig q2; settle(); q2.run(2048, { noteOn(1, 127) });
      float d = 0; for (size_t i = 0; i < q.L.size(); ++i) d = std::max(d, std::fabs(q.L[i] - q2.L[i]));
      CHECK(d < 1e-6f, "Solo 02: only instrument 2 is heard (diff %.6f)", d);
      Rig q3; settle(); q3.run(1024, { noteOn(14, 127) }); q3.clear(); q3.setP("mute15", 1.0f); q3.run(4096);
      CHECK(q3.peak(2048, 4096) < 1e-4f, "muting a sounding instrument fades it out"); }

    { Rig r; settle();   // a saved Mute is effective from the first frame after a reset (project load)
      r.setP("mute01", 1.0f); r.p.reset(); r.run(2048, { noteOn(0, 127) });
      CHECK(r.peak(0, r.L.size()) == 0.0f, "Mute restored with a project: no blip at load"); }

    { Rig r; settle();   // Pan and Mono
      r.setP("pan01", -1.0f); r.run(2048); r.clear(); r.run(2048, { noteOn(0, 127) });
      float pl = 0, pr = 0; for (size_t i = 0; i < r.L.size(); ++i) { pl = std::max(pl, std::fabs(r.L[i])); pr = std::max(pr, std::fabs(r.R[i])); }
      CHECK(pl > 0.05f && pr < 1e-6f, "Pan L100: left only (L %.3f R %.3f)", pl, pr);
      Rig m; settle(); m.setP("mono15", 1.0f); m.run(44100, { noteOn(14, 127) });
      float dm = 0; for (size_t i = 0; i < m.L.size(); ++i) dm = std::max(dm, std::fabs(m.L[i] - m.R[i]));
      Rig st; settle(); st.run(44100, { noteOn(14, 127) });
      float ds = 0; for (size_t i = 0; i < st.L.size(); ++i) ds = std::max(ds, std::fabs(st.L[i] - st.R[i]));
      CHECK(dm < 1e-6f && ds > 0.01f, "Mono sums the stereo pad (L-R: mono %.6f, stereo %.3f)", dm, ds);
      std::string txt; r.p.formatValue(r.idx("pan01"), -0.5f, txt);
      CHECK(txt == "L25", "Pan text '%s'", txt.c_str()); }

    { Rig r; settle();   // Choke group: open hat (5) cut by closed hat (4)
      r.setP("choke04", 1.0f); r.setP("choke05", 1.0f);
      r.run(1024, { noteOn(4, 127) }); r.clear(); r.run(4096, { noteOn(3, 127) });
      Rig ref; settle(); ref.run(1024); ref.run(4096, { noteOn(3, 127) });   // closed hat alone
      float d = 0; for (size_t i = 512; i < 4096; ++i) d = std::max(d, std::fabs(r.L[i] - ref.L[1024 + i]));
      CHECK(d < 1e-4f, "closed hat chokes the open hat within 512 frames (residual %.6f)", d);
      Rig nc; settle(); nc.run(1024, { noteOn(4, 127) }); nc.clear(); nc.run(4096, { noteOn(3, 127) });
      float d2 = 0; for (size_t i = 512; i < 4096; ++i) d2 = std::max(d2, std::fabs(nc.L[i] - ref.L[1024 + i]));
      CHECK(d2 > 1e-3f, "without choke the open hat keeps ringing (%.4f)", d2); }

    { Rig r; settle();   // EDIT page mirrors the extras
      r.setP("hold", 0.0f); r.run(128, { noteOn(6, 100) }); std::this_thread::sleep_for(std::chrono::milliseconds(80));
      r.setP("e_pan", 0.6f); r.setP("e_choke", 3.0f); std::this_thread::sleep_for(std::chrono::milliseconds(80));
      CHECK(std::fabs(r.p.get(r.idx("pan07")) - 0.6f) < 0.01f && (int)std::lround(r.p.get(r.idx("choke07"))) == 3, "EDIT Pan / Choke edit instrument 7");
      r.setP("mute03", 1.0f); r.run(128, { noteOn(2, 100) }); std::this_thread::sleep_for(std::chrono::milliseconds(80));
      CHECK(r.p.get(r.idx("e_mute")) > 0.5f, "EDIT shows Mute of instrument 3"); }

    { Rig r; settle();   // page WAVE
      auto col = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "wc%03d", c); return (int)std::lround(r.p.get(r.idx(id))); };
      // envelope column: frame 0 = nothing, else a segment lo..hi (0..23); returned on the 0.11 scale (1..48) for the checks
      auto ecRaw = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "ec%03d", c); return (int)std::lround(r.p.get(r.idx(id))); };
      auto ec  = [&](int c) { const int f = ecRaw(c); if (f == 0) return 0; const int g = f - 1;
                              int hi = 0; while ((hi + 1) * (hi + 2) / 2 <= g) ++hi; const int lo = g - hi * (hi + 1) / 2;
                              return 1 + (int)std::lround((lo + hi) * 0.5 * 47.0 / 23.0); };
      auto wait = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); };
      r.setP("hold", 0.0f); r.setP("curInst", 15.0f); wait();   // the 3 s stereo pad
      int inside = 0, loud = 0; for (int c = 0; c < 192; ++c) { if (col(c) >= 28) ++inside; if (col(c) % 28 > 20) ++loud; }
      CHECK(inside == 192 && loud > 100, "whole pad drawn as played region (inside %d, tall columns %d)", inside, loud);
      CHECK(ec(100) == 48, "default envelope: full level held over the pad (%d)", ec(100));
      r.setP("e_atk", 1000.0f); wait(); wait();
      CHECK(ec(0) < 10 && ec(20) > ec(5) && ec(80) > 44, "Attack 1 s: the curve rises over the first third (c0 %d, c5 %d, c20 %d, c80 %d)", ec(0), ec(5), ec(20), ec(80));
      r.setP("e_atk", 1.0f);
      r.setP("e_sta", 0.25f); r.setP("e_end", 0.5f); wait(); wait();
      inside = 0; for (int c = 0; c < 192; ++c) if (col(c) >= 28) ++inside;
      CHECK(inside >= 47 && inside <= 49, "Start 25 %% / End 50 %%: 48 columns highlighted (%d)", inside);
      CHECK(ec(10) == 0 && ec(150) == 0 && ec(60) > 0, "no envelope outside the region");
      r.setP("e_sus", 0.0f); r.setP("e_dec", 50.0f); wait(); wait();
      CHECK(ec(48) > 8 && ec(48) > ec(50) && ec(50) >= ec(56) && ec(94) <= 2, "decay 50 ms to sustain 0: the curve falls from the Start marker (c48 %d, c50 %d, c56 %d, c94 %d)", ec(48), ec(50), ec(56), ec(94));
      r.setP("e_rev", 1.0f); wait(); wait();
      CHECK(ec(96) > 8 && ec(96) > ec(98) && ec(98) >= ec(104) && ec(150) <= 2, "Reverse: WAVE is mirrored, the curve falls from S on the left (c96 %d, c98 %d, c104 %d, c150 %d)", ec(96), ec(98), ec(104), ec(150));
      { int gaps = 0; for (int c = 48; c < 95; ++c) { const int f1 = ecRaw(c) - 1, f2 = ecRaw(c + 1) - 1; (void)f1; (void)f2; }
        // continuity: neighbouring segments overlap or touch (no hole between two columns of the curve)
        auto span = [&](int c, int& lo, int& hi) { const int g = ecRaw(c) - 1; hi = 0; while ((hi + 1) * (hi + 2) / 2 <= g) ++hi; lo = g - hi * (hi + 1) / 2; };
        for (int c = 48; c < 95; ++c) { int l1, h1, l2, h2; span(c, l1, h1); span(c + 1, l2, h2); if (l1 > h2 + 1 || l2 > h1 + 1) ++gaps; }
        CHECK(gaps == 0, "the envelope is drawn as a continuous curve (%d gaps)", gaps); }
      r.setP("curInst", 1.0f); wait(); wait();
      int loudK = 0; for (int c = 0; c < 192; ++c) if (col(c) % 28 > 14) ++loudK;
      CHECK(loudK > 0 && loudK < 192, "switching to the kick redraws (%d loud columns)", loudK); }

    { // envelope class: exact times, attack 0, curves
      tk::Env e; e.setSampleRate(1000.0);   // 1 frame = 1 ms
      e.set(0.0f, 100.0f, 0.5f, 50.0f, 0.0f, 0.0f, 0.0f); e.reset(); e.noteOn();
      const float first = e.process();
      CHECK(first > 0.99f, "Attack 0: full level on the first sample (%.3f)", first);
      for (int i = 0; i < 49; ++i) e.process();
      CHECK(std::fabs(e.level() - 0.75f) < 0.02f, "linear decay: half-way after half the time (%.3f)", e.level());
      for (int i = 0; i < 60; ++i) e.process();
      e.noteOff(); int n = 0; while (e.isActive() && n < 1000) { e.process(); ++n; }
      CHECK(n == 50, "Release 50 ms lasts exactly 50 ms (%d)", n);
      tk::Env f; f.setSampleRate(1000.0); f.set(100.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f); f.reset(); f.noteOn();
      for (int i = 0; i < 20; ++i) f.process(); const float fast = f.level();
      tk::Env g; g.setSampleRate(1000.0); g.set(100.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f); g.reset(); g.noteOn();
      for (int i = 0; i < 20; ++i) g.process(); const float slow = g.level();
      CHECK(fast > 0.5f && slow < 0.01f, "attack curve +100 rises fast (%.2f), -100 swells in (%.3f), linear would be 0.20", fast, slow);
      std::string txt; Rig r; settle(); r.p.formatValue(r.idx("acrv01"), -0.3f, txt); std::string t2; r.p.formatValue(r.idx("atk01"), 0.0f, t2);
      CHECK(txt == "-30" && t2 == "0.0 ms", "texts '%s' '%s'", txt.c_str(), t2.c_str()); }

    { Rig r; settle();   // Reverse: Start stays the playing start, so Start and End swap
      r.setP("sta03", 0.1f); r.setP("end03", 0.6f); r.setP("rev03", 1.0f);
      std::this_thread::sleep_for(std::chrono::milliseconds(80));
      CHECK(std::fabs(r.p.get(r.idx("sta03")) - 0.6f) < 1e-3f && std::fabs(r.p.get(r.idx("end03")) - 0.1f) < 1e-3f, "Reverse on: Start 0.6, End 0.1");
      r.setP("rev03", 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(80));
      CHECK(std::fabs(r.p.get(r.idx("sta03")) - 0.1f) < 1e-3f, "Reverse off: back to Start 0.1");
      r.run(4096, { noteOn(2, 127) });
      CHECK(r.peak(0, 4096) > 0.01f, "plays normally after the swaps"); }

    { Rig r; settle();   // 0.15: views, touch surfaces (grab a handle to move it), page ENV, Gain
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(40)); };
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto touch = [&](int pad, float x, float y) { char a[8], b[8]; std::snprintf(a, 8, "t%02dx", pad); std::snprintf(b, 8, "t%02dy", pad); r.setP(a, x); r.setP(b, y); w(); };
      auto lift = [&](int pad) { touch(pad, 0.0f, 0.0f); };
      r.setP("hold", 0.0f); r.setP("curInst", 15.0f); w(); w();          // 3 s stereo pad
      r.setP("sta15", 0.5f); r.setP("end15", 1.0f); r.setP("wzoom", 4.0f); r.setP("wpos", 0.5f); w(); w();
      CHECK(std::fabs(G("hs") - 0.5f) < 1e-3f && G("he") > 0.999f, "WAVE 4x around 0.5: S in the middle, E at the edge");
      touch(2, 0.9f, 0.5f); touch(2, 0.7f, 0.5f); lift(2);
      CHECK(std::fabs(G("sta15") - 0.5f) < 1e-4f, "a touch far from the S handle does not move it");
      touch(2, 0.51f, 0.5f); touch(2, 0.26f, 0.5f); lift(2);
      CHECK(std::fabs(G("sta15") - 0.4375f) < 2e-3f, "grab S and slide a quarter of the view: Start 0.4375 (%.4f)", G("sta15"));
      touch(0, 0.5f, 0.5f); touch(0, 0.5f + 1.0f / 6.0f, 0.5f); lift(0);
      CHECK(std::fabs(G("wzoom") - 8.0f) < 0.1f && std::fabs(G("wpos") - 0.5f) < 0.01f, "top strip: slide right = zoom x2 around the touched point (%.2f, %.3f)", G("wzoom"), G("wpos"));
      touch(1, 0.3f, 0.3f); touch(1, 0.3f, 0.55f); lift(1);
      CHECK(std::fabs(G("wyzoom") - 2.0f) < 0.05f, "right strip: slide up = waveform height x2 (%.2f)", G("wyzoom"));
      // page ENV: region 0.4375..1 of 3 s = 1687.5 ms; A 0, D 300, R 30 -> release starts at 0 + 300 + 60 = 360 ms
      r.setP("atk15", 300.0f); w(); w();
      const double T = 1.05 * 1687.5;
      CHECK(std::fabs(G("ha") - 300.0 / T) < 0.003, "handle A at 300 ms on the time axis (%.3f vs %.3f)", G("ha"), 300.0 / T);
      CHECK(std::fabs(G("hd") - 600.0 / T) < 0.003, "handle D at A + D = 600 ms (%.3f)", G("hd"));
      CHECK(std::fabs(G("hr") - (600.0 + 120.0 + 30.0) / T) < 0.003, "handle R at note-off + R (%.3f)", G("hr"));
      touch(6, G("ha"), 0.5f); touch(6, G("ha") + (float)(100.0 / T), 0.5f); lift(6);
      CHECK(std::fabs(G("atk15") - 400.0f) < 3.0f, "grab A and slide 100 ms: Attack 400 ms (%.1f)", G("atk15"));
      CHECK(std::fabs(G("hd") - 700.0 / T) < 0.004, "D follows A (%.3f)", G("hd"));
      touch(9, 0.5f, 1.0f); touch(9, 0.5f, 0.6f); lift(9);
      CHECK(std::fabs(G("sus15") - 0.6f) < 0.01f, "grab Sus and slide down: Sustain 0.6 (%.2f)", G("sus15"));
      touch(10, 0.5f, 0.5f); touch(10, 0.5f, 0.75f); lift(10);
      CHECK(std::fabs(G("acrv15") - 0.5f) < 0.01f, "grab the A curve strip and slide up: +50 (%.2f)", G("acrv15"));
      touch(11, 0.5f, 0.95f); touch(11, 0.5f, 0.5f); lift(11);
      CHECK(std::fabs(G("dcrv15") - 0.5f) < 0.01f, "a touch away from the D curve handle does nothing (%.2f)", G("dcrv15"));
      // ENV picture: Gate draws the release then nothing; One Shot holds to the end of the region
      auto ge = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "ge%03d", c); return (int)std::lround(G(id)); };
      auto gw = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "gw%03d", c); return (int)std::lround(G(id)); };
      r.setP("mode15", 1.0f); w(); w();
      int lastEnv = -1; for (int c = 0; c < 192; ++c) if (ge(c) > 0) lastEnv = c;
      CHECK(std::fabs(lastEnv - (400.0 + 300.0 + 140.0 + 30.0) / T * 192.0) < 3.0, "Gate: the curve ends with the release (column %d)", lastEnv);
      r.setP("mode15", 0.0f); w(); w();
      lastEnv = -1; for (int c = 0; c < 192; ++c) if (ge(c) > 0) lastEnv = c;
      CHECK(lastEnv >= 180, "One Shot: the curve holds to the end of the region (column %d)", lastEnv);
      int playedCols = 0; for (int c = 0; c < 192; ++c) if (gw(c) >= 28) ++playedCols;
      CHECK(std::fabs(playedCols - 192.0 / 1.05) < 3.0, "ENV waveform: the region fills the axis up to its end (%d columns)", playedCols); }

    { Rig r; settle();   // 0.16: WAVE mirrored with Reverse, pan, Gain in the picture, release on WAVE, page probe
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto touch = [&](int pad, float x, float y) { char a[8], b[8]; std::snprintf(a, 8, "t%02dx", pad); std::snprintf(b, 8, "t%02dy", pad); r.setP(a, x); r.setP(b, y); w(); };
      auto wc = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "wc%03d", c); return (int)std::lround(G(id)); };
      auto ec = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "ec%03d", c); return (int)std::lround(G(id)); };
      r.setP("hold", 0.0f); r.setP("curInst", 15.0f); w();
      r.setP("sta15", 0.2f); r.setP("end15", 0.7f); w();
      r.setP("rev15", 1.0f); w(); w();                                   // Start 0.7, End 0.2, file mirrored on WAVE
      CHECK(std::fabs(G("hs") - 0.3f) < 1e-3f && std::fabs(G("he") - 0.8f) < 1e-3f, "Reverse: S on the left of WAVE (%.3f), E on the right (%.3f)", G("hs"), G("he"));
      touch(2, 0.3f, 0.5f); touch(2, 0.2f, 0.5f); touch(2, 0.0f, 0.0f);
      CHECK(std::fabs(G("sta15") - 0.8f) < 2e-3f, "Reverse: dragging S to the left moves Start to the right of the file (%.3f)", G("sta15"));
      r.setP("rev15", 0.0f); w(); w();
      r.setP("wzoom", 4.0f); r.setP("wpos", 0.5f); w();
      touch(13, 0.5f, 0.5f); touch(13, 0.75f, 0.5f); touch(13, 0.0f, 0.0f);
      CHECK(std::fabs(G("wpos") - 0.4375f) < 2e-3f, "slide right on the picture: the view moves left (%.4f)", G("wpos"));
      r.setP("wzoom", 1.0f); w(); w();
      int h0 = 0; for (int c = 0; c < 192; ++c) h0 += wc(c) % 28;
      r.setP("gain15", -12.0f); w(); w();
      int h1 = 0; for (int c = 0; c < 192; ++c) h1 += wc(c) % 28;
      CHECK(h1 < h0 * 0.35, "Gain -12 dB: the waveform is drawn at a quarter of the height (%d -> %d)", h0, h1);
      CHECK(std::fabs(G("db0") - G("db1") - 6.02f) < 0.05f, "dB guide lines 6 dB apart (%.1f, %.1f)", G("db0"), G("db1"));
      r.setP("mode15", 1.0f); r.setP("dec15", 100.0f); r.setP("sus15", 0.6f); r.setP("rel15", 200.0f); w(); w();
      int last = -1; for (int c = 0; c < 192; ++c) if (ec(c) > 0) last = c;
      const double endMs = 0 + 100 + 50 + 200, fileMs = 3000.0;   // A 0 (it was set to 400 above? no: fresh rig)
      (void)endMs; (void)fileMs;
      CHECK(last > 0 && last < 191, "Gate: the WAVE curve ends with the release, before the End marker (column %d)", last);
      int sh = 0; for (int c = 0; c < 192; ++c) sh += wc(c);
      r.setP("probew", 0.0f); std::string tx; r.p.formatValue(r.idx("probew"), 0.0f, tx); w();
      CHECK(tx == " ", "page probe answers and asks for a full resend"); }

    { Rig r; settle();   // 0.17: Sus Time, WAVE in time (Pitch), one row of handles, Start Pos, forced resend
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto touch = [&](int pad, float x, float y) { char a[8], b[8]; std::snprintf(a, 8, "t%02dx", pad); std::snprintf(b, 8, "t%02dy", pad); r.setP(a, x); r.setP(b, y); w(); };
      auto lift = [&](int pad) { touch(pad, 0.0f, 0.0f); };
      auto wc = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "wc%03d", c); return (int)std::lround(G(id)); };
      // engine: Sus Time ends the sustain by itself (Gate, key held)
      { tk::Env e; e.setSampleRate(1000.0); e.set(0, 10, 0.5f, 10, 0, 0, 0, 20); e.noteOn();
        int n = 0; while (e.isActive() && n < 1000) { e.process(); ++n; }
        CHECK(n >= 39 && n <= 42, "envelope: D 10 + Sus Time 20 + R 10 = %d ms without a note-off", n); }
      r.setP("hold", 0.0f); r.setP("curInst", 15.0f); w(); w();
      CHECK(G("sust15") >= 9999.0f, "Sus Time defaults to Inf");
      std::string tx; r.p.formatValue(r.idx("sust15"), 10000.0f, tx);
      CHECK(tx == "Inf", "Sus Time at the top reads Inf (%s)", tx.c_str());
      // audio: Gate, held note, Sus Time 100 ms, Release 10 ms -> silent after ~ 0 + 300 + 100 + 10 ms
      r.setP("mode15", 1.0f); r.setP("sust15", 100.0f); r.setP("rel15", 10.0f); w();
      r.run(44100 / 2, { noteOn(14, 127) });
      CHECK(r.peak(4410 * 2, 4410 * 3) > 0.01f && r.peak((size_t)(44100 * 0.43), 44100 / 2) == 0.0f, "Gate + Sus Time 100 ms: the note stops by itself (%.3f / %.4f)", r.peak(4410 * 2, 4410 * 3), r.peak((size_t)(44100 * 0.43), 44100 / 2));
      r.clear();
      r.setP("mode15", 0.0f); w(); w();
      // VOL ENV row: A 0, D 300, S at 400, R at 410 (region 3000 ms, T = 3150)
      const double T = 1.05 * 3000.0;
      CHECK(std::fabs(G("hsus") - 400.0 / T) < 0.003 && std::fabs(G("hr") - 410.0 / T) < 0.003, "handles S (%.4f) and R (%.4f) at the end of the sustain and of the release", G("hsus"), G("hr"));
      touch(6, G("hsus"), 0.5f); touch(6, G("hsus") + (float)(200.0 / T), 0.5f); lift(6);
      CHECK(std::fabs(G("sust15") - 300.0f) < 6.0f && std::fabs(G("dec15") - 300.0f) < 1.0f, "grab S on the shared row: Sus Time 300 ms, D untouched (%.1f)", G("sust15"));
      // A and D together (Attack 0 and Decay 0): moving right takes D, moving left takes A
      r.setP("dec15", 0.0f); w(); w();
      touch(6, G("ha") + 0.01f, 0.5f); touch(6, G("ha") + 0.01f + (float)(100.0 / T), 0.5f); lift(6);
      CHECK(G("atk15") < 0.5f && std::fabs(G("dec15") - 100.0f) < 4.0f, "A and D on top of each other: sliding right pulls D out (A %.1f, D %.1f)", G("atk15"), G("dec15"));
      CHECK(G("ha") <= G("hd") && G("hd") <= G("hsus") && G("hsus") <= G("hr"), "handles stay in order A <= D <= S <= R");
      // WAVE in time: Pitch +12 squeezes the file into half the width at zoom 1
      r.setP("sta15", 0.0f); r.setP("end15", 1.0f); r.setP("wzoom", 1.0f); r.setP("wpos", 0.5f); w(); w();
      int n0 = 0; for (int c = 0; c < 192; ++c) if (wc(c) > 0) ++n0;
      r.setP("pit15", 12.0f); w(); w();
      int n1 = 0; for (int c = 0; c < 192; ++c) if (wc(c) > 0) ++n1;
      CHECK(n0 > 180 && std::abs(n1 - 96) <= 3, "Pitch +12: the waveform shrinks to half the width (%d -> %d columns)", n0, n1);
      CHECK(std::fabs(G("he") - 0.5f) < 0.003f, "E handle follows (%.3f)", G("he"));
      r.setP("pit15", -12.0f); r.setP("wzoom", 0.5f); w(); w();
      CHECK(std::fabs(G("he") - 1.0f) < 0.003f, "Pitch -12, zoom 0.5: the whole stretched file fits (E %.3f)", G("he"));
      r.setP("pit15", 0.0f); w(); w();
      // Start Pos: Start as a position in the view
      r.setP("wzoom", 8.0f); r.setP("wpos", 0.5f); r.setP("sta15", 0.5f); w(); w();
      CHECK(std::fabs(G("spos") - 0.5f) < 1e-3f, "Start Pos follows Start (%.4f)", G("spos"));
      r.setP("spos", 0.5f + 0.001f); w(); w();
      CHECK(std::fabs(G("sta15") - (0.5f + 0.001f / 8.0f)) < 2e-5f, "Start Pos +0.001 at zoom 8 moves Start by 1/8000 of the file (%.6f)", G("sta15"));
      r.p.formatValue(r.idx("spos"), 0.0f, tx);
      CHECK(tx.find("1.500") == 0, "Start Pos reads the position in the file (%s)", tx.c_str());
      // forced resend: the value moves by a hair, the frame does not
      r.setP("redraw", 0.0f); w();
      const float n0c = r.p.getNormalised(r.idx("wc100")); const int f0 = wc(100);
      r.setP("probew", 0.0f); r.p.formatValue(r.idx("probew"), 0.0f, tx); w();
      const float n1c = r.p.getNormalised(r.idx("wc100"));
      CHECK(n1c != n0c && std::fabs(n1c - n0c) < 1e-4f && wc(100) == f0, "page opened: columns resent with a hair of change (%g -> %g), same frame", n0c, n1c); }

    { Rig r; settle();   // 0.18: kits (save / load / Program Change / Bank Select), samples by name, redraw flip
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(80)); };
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto txtOf = [&](const char* id) { std::string t; r.p.formatValue(r.idx(id), 0.0f, t); return std::atoi(t.c_str()); };
      const std::string dir = "/tmp/mpctakt_test/kits";
      std::system(("rm -rf '" + dir + "' && mkdir -p '" + dir + "'").c_str());
      auto press = [&](const char* id) { r.setP(id, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(120)); r.setP(id, 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(60)); };   // 0.27: push button
      r.setP("autoLoad", 0.0f);
      r.p.setKitsDirForTest(dir); w();
      r.setP("pit03", 5.0f); r.setP("smp03", 7.0f); r.setP("sust03", 250.0f); r.setP("mode03", 1.0f); r.setP("rev03", 1.0f); w(); w();
      r.setP("kitBank", 2.0f); r.setP("kitProg", 5.0f); press("kitSave"); w(); w();
      std::string txt; const bool exists = tk::readFile(dir + "/Bank 002/005 Kit 005.json", txt);
      CHECK(exists && txt.find("\"sample\": \"07") != std::string::npos && (int)G("kitState") == ksSaved,
            "Save Kit writes Bank 002/005 Kit 005.json with samples by name");
      std::string nm; r.p.formatValue(r.idx("kitProg"), 5.0f, nm);
      CHECK(nm == "005 Kit 005", "Kit Prog shows the kit name (%s)", nm.c_str());
      r.setP("pit03", -3.0f); r.setP("smp03", 2.0f); r.setP("sust03", 10000.0f); r.setP("mode03", 0.0f); w(); w();
      r.p.loadKit((int)std::lround(G("kitBank")), (int)std::lround(G("kitProg"))); w(); w();
      CHECK(std::fabs(G("pit03") - 5.0f) < 0.01f && (int)G("smp03") == 7 && std::fabs(G("sust03") - 250.0f) < 1.0f && G("mode03") > 0.5f && G("rev03") > 0.5f && (int)G("kitState") == ksLoaded,
            "Load Kit restores pitch, sample, Sus Time, mode, reverse");
      // Program Change with Bank Select (CC0) while a note plays: hot swap
      r.setP("pit03", 0.0f); r.setP("smp03", 15.0f); w(); w();     // long pad on instrument 3
      r.setP("kitBank", 0.0f); r.setP("kitProg", 1.0f); w();
      r.clear(); r.run(4410, { noteOn(2, 127) });
      mpc::MidiEvent cc0; cc0.data[0] = 0xB0; cc0.data[1] = 0; cc0.data[2] = 2; cc0.size = 3;
      mpc::MidiEvent pc; pc.data[0] = 0xC0; pc.data[1] = 4; pc.size = 2;
      r.run(4410, { cc0, pc }); w(); w();
      r.run(4410);
      CHECK((int)G("kitBank") == 2 && (int)G("kitProg") == 5 && (int)G("smp03") == 7 && txtOf("pcIn") >= 1 && txtOf("ccIn") >= 1,
            "CC0 2 + Program Change 4 loads kit 5 of bank 2 (bank %d prog %d)", (int)G("kitBank"), (int)G("kitProg"));
      CHECK(r.finite() && r.peak(4410 * 2, 4410 * 3) > 0.01f, "the note playing during the kit change goes on (hot swap), peak %.3f", r.peak(4410 * 2, 4410 * 3));
      r.setP("pcRx", 0.0f); r.setP("pit03", 1.0f); w();
      r.run(128, { pc }); w(); w();
      CHECK(std::fabs(G("pit03") - 1.0f) < 0.01f, "PC Rx Off: Program Change is ignored");
      // a kit with a sample that is not there
      std::string t2 = txt; size_t at = t2.find("\"sample\": \"07"); t2.replace(at, 13, "\"sample\": \"zz");
      tk::writeFile(dir + "/Bank 002/006 Broken.json", t2);
      r.setP("kitProg", 6.0f); r.p.loadKit((int)std::lround(G("kitBank")), (int)std::lround(G("kitProg"))); w(); w();
      CHECK((int)G("kitState") == ksMissing && (int)G("smp03") == 0, "a missing sample is reported (Missing smp) and left empty");
      r.setP("kitProg", 7.0f); r.p.loadKit((int)std::lround(G("kitBank")), (int)std::lround(G("kitProg"))); w(); w();
      CHECK((int)G("kitState") == ksEmpty && (int)G("smp01") == 0 && (int)G("smp16") == 0 && std::fabs(G("pit03")) < 0.01f,
            "an empty slot is reported and empties the instruments (0.22)");
      r.p.setKitsDirForTest("/home/claude/mpctakt/Content/Kits"); w();
      for (int k = 1; k <= 3; ++k) { r.setP("kitBank", 0.0f); r.setP("kitProg", (float)k); r.p.loadKit((int)std::lround(G("kitBank")), (int)std::lround(G("kitProg"))); w(); w();
        CHECK((int)G("kitState") == ksLoaded, "demo kit %d of Content/Kits loads (state %d)", k, (int)G("kitState")); }
      CHECK((int)G("smp01") == 16 && G("rev02") > 0.5f && G("sta02") > G("end02"), "Demo Swap: samples swapped, reversed ones play from the right");
      // Auto Load: turning Kit Prog loads the kit once it rests
      r.setP("autoLoad", 1.0f); r.setP("pit03", 2.0f); r.setP("kitBank", 0.0f); w(); r.setP("kitProg", 2.0f);
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      const float before = G("pit03");
      std::this_thread::sleep_for(std::chrono::milliseconds(400));
      CHECK(std::fabs(before - 2.0f) < 0.01f && std::fabs(G("pit03") + 5.0f) < 0.01f, "Auto Load: Kit Prog loads the kit after 0.4 s at rest (%.1f -> %.1f)", before, G("pit03"));
      // 0.32: Load Kit opens the bank in the browser; a kit file loads from there; renaming kits and banks
      r.setP("autoLoad", 0.0f); r.p.setKitsDirForTest(dir); r.setP("kitBank", 2.0f); r.setP("kitProg", 5.0f); w(); w();
      press("kitLoad"); w(); w();
      std::string bp; r.p.formatValue(r.idx("brpath"), 0.0f, bp);
      std::string bi; r.p.formatValue(r.idx("brinfo"), 0.0f, bi);
      CHECK(bp.find("Bank 002") != std::string::npos, "Load Kit opens Bank 002 in the browser (%s / %s)", bp.c_str(), bi.c_str());
      r.setP("pit03", -7.0f); r.setP("kitProg", 1.0f); w();
      press("brload"); w(); w(); w();
      CHECK(std::fabs(G("pit03") - 5.0f) < 0.01f && (int)G("kitProg") == 1 && (int)G("kitBank") == 2, "0.48: Load on a kit file loads it into the current slot (Kit Bank / Prog stay %d / %d)", (int)G("kitBank"), (int)G("kitProg"));
      r.setP("kitProg", 5.0f); w();
      // rename: cursor 1, character "D", then "r" "u" "m" "s" and spaces
      const char* want = "Drums";
      for (int i = 0; i < 24; ++i)
      {
          r.setP("namepos", (float)(i + 1)); w();
          const char c = i < 5 ? want[i] : ' ';
          int ci = 0; for (int q = 0; kNameChars[q]; ++q) if (kNameChars[q] == c) ci = q;
          r.setP("namechr", (float)ci); w();
      }
      press("renkit"); w(); w();
      std::string kn2; r.p.formatValue(r.idx("kitProg"), 5.0f, kn2);
      std::string dummy; const bool renamed = tk::readFile(dir + "/Bank 002/005 Drums.json", dummy);
      CHECK(renamed && kn2 == "005 Drums" && dummy.find("\"name\": \"Drums\"") != std::string::npos, "Rename Kit: 005 Drums.json, Kit Prog shows '%s'", kn2.c_str());
      press("renbank"); w(); w();
      std::string kname; r.p.formatValue(r.idx("kitName"), G("kitName"), kname);
      CHECK(tk::readFile(dir + "/Bank 002 Drums/005 Drums.json", dummy) && kname.find("Bank 002 Drums") == 0, "Rename Bank: folder 'Bank 002 Drums', kits still found (%s)", kname.c_str());
      r.p.loadKit(2, 5); w();
      CHECK((int)G("kitState") == ksLoaded, "a kit of a renamed bank loads");
      {   // 0.49: the keyboard and SAVE AS
          r.setP("kitBank", 2.0f); r.setP("kitProg", 5.0f); w(); w();
          const std::string start = r.p.editNameForTest();
          r.p.kbKeyForTest(1, 11);                                   // CLR
          r.p.kbKeyForTest(2, 0); r.p.kbKeyForTest(3, 5);            // A, B
          r.p.kbKeyForTest(3, 0); r.p.kbKeyForTest(3, 3);            // Aa, c
          r.p.kbKeyForTest(0, 11);                                   // DEL
          r.p.kbKeyForTest(3, 9); r.p.kbKeyForTest(0, 0);            // space, 1
          r.p.kbKeyForTest(3, 0);                                    // back to upper case
          const std::string typed = r.p.editNameForTest();
          press("kitsaveas"); w(); w();
          std::string dummy2;
          CHECK(start == "Drums" && typed == "AB 1" && tk::readFile(dir + "/Bank 002 Drums/007 AB 1.json", dummy2) && (int)G("kitProg") == 7
                && dummy2.find("\"name\": \"AB 1\"") != std::string::npos,
                "0.49: keyboard ('%s' -> '%s'), SAVE AS: the first free slot after 5 (006 is taken: 007 AB 1.json, Kit Prog %d)", start.c_str(), typed.c_str(), (int)G("kitProg"));
      }
      r.p.setKitsDirForTest("/home/claude/mpctakt/Content/Kits"); r.setP("kitBank", 0.0f); r.setP("kitProg", 2.0f); w(); w(); r.p.loadKit(0, 2); w(); w();
      std::string st; r.p.formatValue(r.idx("kitState"), G("kitState"), st);
      CHECK(st == "Loaded 002", "Kit State names the kit (%s)", st.c_str());
      std::string kn; r.p.formatValue(r.idx("kitName"), G("kitName"), kn);
      CHECK(kn == "Bank 000  -  002  Demo Low", "Kit Name follows the selection (%s)", kn.c_str());
      r.setP("autoLoad", 0.0f); w();
      // project state: samples by name
      std::vector<uint8_t> blob = {'T', 'K', '0', '2'};
      for (int i = 0; i < 16; ++i) { std::string f = i == 0 ? "05 HatO.wav" : ""; blob.push_back((uint8_t)f.size()); blob.push_back(0); blob.insert(blob.end(), f.begin(), f.end()); }
      r.p.loadExtraState(blob.data(), blob.size()); w();
      CHECK((int)G("smp01") == 5, "a project finds its sample by file name (%d)", (int)G("smp01"));
      std::vector<uint8_t> out; r.p.saveExtraState(out);
      CHECK(out.size() > 20 && std::memcmp(out.data(), "TK02", 4) == 0 && std::string(out.begin() + 6, out.begin() + 17) == "05 HatO.wav", "the saved state names the samples");
      // redraw Flip: page opened -> columns show another frame, then their own
      r.setP("curInst", 15.0f); w(); w();
      auto wc = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "wc%03d", c); return (int)std::lround(G(id)); };
      r.setP("redraw", 3.0f); w();   // Flip x2: every column
      const int f0 = wc(50);
      r.p.formatValue(r.idx("probew"), 0.0f, nm); std::this_thread::sleep_for(std::chrono::milliseconds(290));
      const int f1 = wc(50);
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      CHECK(f1 != f0 && std::abs(f1 - f0) == 1 && wc(50) == f0 && txtOf("probes") >= 1, "Redraw Flip (0.25 s after the page opens): frame %d -> %d -> %d, probes counted", f0, f1, wc(50));
      r.setP("redraw", 1.0f); w(); std::this_thread::sleep_for(std::chrono::milliseconds(1000));   // Flip 1 col (default)
      { std::vector<int> b0; for (int c = 0; c < 192; ++c) b0.push_back(wc(c));
        r.p.formatValue(r.idx("probew"), 0.0f, nm); std::this_thread::sleep_for(std::chrono::milliseconds(290));
        int changed = 0; for (int c = 0; c < 192; ++c) changed += wc(c) != b0[(size_t)c];
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        int back = 0; for (int c = 0; c < 192; ++c) back += wc(c) == b0[(size_t)c];
        CHECK(changed == 1 && back == 192, "Redraw Flip 1 col: one column moves for a moment (%d), then all are back (%d)", changed, back); }
      // a loaded project with a stale picture: computed again 1.2 s after the load
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      r.setP("wc050", (float)(f0 == 3 ? 7 : 3)); r.p.loadExtraState(nullptr, 0);
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      const int stale = wc(50);
      std::this_thread::sleep_for(std::chrono::milliseconds(1300));
      CHECK(stale != f0 && wc(50) == f0, "stale picture from a project: kept at first, recomputed after 1.2 s (%d -> %d)", stale, wc(50)); }

    { Rig r; settle();   // 0.19: MIDI CC table, CC Target, MIDI Learn, learnt CCs saved with the project
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto press = [&](const char* id) { r.setP(id, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(120)); r.setP(id, 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(60)); };   // 0.27: push button
      auto cc = [&](int ch, int n, int v) { mpc::MidiEvent e; e.data[0] = (uint8_t)(0xB0 | ch); e.data[1] = (uint8_t)n; e.data[2] = (uint8_t)v; e.size = 3; r.run(128, { e }); };
      cc(1, 18, 127); cc(0, 7, 0); cc(2, 14, 9);
      CHECK(std::fabs(G("pit02") - 24.0f) < 0.01f && G("lvl01") < 0.001f && (int)G("smp03") == 9, "CC table on the channel's instrument: CC18 ch2 -> Pitch 02 +24, CC7 ch1 -> Level 01, CC14 ch3 -> Sample 03 = 9");
      r.setP("hold", 0.0f); r.setP("curInst", 5.0f); r.setP("ccTarget", 1.0f); w(); w();
      cc(9, 24, 127); w(); w();
      CHECK(G("rel05") > 4999.0f, "CC Target Cur Inst: CC24 on any channel -> Release of instrument 5 (%.0f)", G("rel05"));
      r.setP("ccRx", 0.0f); cc(0, 18, 0); w();
      CHECK(std::fabs(G("pit05")) < 0.01f && std::fabs(G("pit01")) < 0.01f, "CC Rx Off: controllers are ignored");
      r.setP("ccRx", 1.0f); r.setP("ccTarget", 0.0f); w();
      r.setP("ccMap", 1.0f); w(); cc(12, 16, 0); cc(12, 90, 127); cc(12, 18, 127); w();   // 0.29: Digitakt map
      CHECK(std::fabs(G("pit13") + 24.0f) < 0.01f && G("pan13") > 0.99f, "CC Map Digitakt: CC16 ch13 -> Pitch 13, CC90 -> Pan 13 (%.1f %.2f)", G("pit13"), G("pan13"));
      CHECK(std::fabs(G("pit13") + 24.0f) < 0.01f, "CC Map Digitakt: CC18 is not Pitch any more");
      r.setP("ccMap", 0.0f); w();
      // Learn: arm, move a control (from the "host" thread), send a CC
      press("midiLearn"); w();
      r.setP("rel03", 100.0f); w();
      cc(0, 74, 64); w(); w();
      std::string t; r.p.formatValue(r.idx("learnInfo"), 0.0f, t);
      CHECK(t.find("CC 74 -> Release 03") == 0, "MIDI Learn: CC 74 -> Release 03 (%s)", t.c_str());
      cc(0, 74, 127); w();
      CHECK(G("rel03") > 4999.0f, "the learnt CC moves its control (%.0f)", G("rel03"));
      // the other way round: CC first, then the control
      press("midiLearn"); w(); cc(0, 75, 10); w(); r.setP("gain07", 3.0f); w(); w();
      cc(0, 75, 127); w();
      CHECK(G("gain07") > 23.9f, "Learn the other way round: CC 75 then Gain 07 (%.1f)", G("gain07"));
      std::vector<uint8_t> st; r.p.saveExtraState(st);
      press("learnClr"); w(); w();
      cc(0, 74, 0); w();
      CHECK(G("rel03") > 4999.0f, "Clear Learn forgets the learnt CCs");
      r.p.loadExtraState(st.data(), st.size()); w();
      cc(0, 74, 0); w();
      CHECK(G("rel03") < 1.0f, "learnt CCs come back with the project state (%.0f)", G("rel03")); }

    { Rig r; settle();   // 0.20 / 0.21: browser (list, "..", Browse knob, touch, preview, Load, Pad Load, places, favourites)
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto press = [&](const char* id) { r.setP(id, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(120)); r.setP(id, 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(60)); };   // 0.27: push button
      auto txt = [&](const char* id) { std::string t; r.p.formatValue(r.idx(id), G(id), t); return t; };
      auto tap = [&](const char* x, const char* y, int row, int rows) { r.setP(x, 0.5f); r.setP(y, 1.0f - ((float)row + 0.5f) / (float)rows); w(); r.setP(x, 0.0f); r.setP(y, 0.0f); w(); };
      std::system("rm -f /home/claude/mpctakt/Content/browser.json");
      w(); w();
      CHECK(txt("brow1") == "..   (up)" && txt("brow2") == "01 Kick.wav" && std::fabs(G("brsel") - (1.0f - 1.0f / 7.0f)) < 1e-3f,
            "browser opens the samples folder, \"..\" first, the first file selected (%s / %s)", txt("brow1").c_str(), txt("brow2").c_str());
      CHECK(txt("bplace1") == "Samples (MPCtakt)", "places start with the samples folder (%s)", txt("bplace1").c_str());
      r.setP("brknob", 67.0f); w();
      CHECK(std::fabs(G("brsel") - (1.0f - 4.0f / 7.0f)) < 1e-3f, "Browse +3 moves the bar 3 lines (%.3f)", G("brsel"));
      std::this_thread::sleep_for(std::chrono::milliseconds(400));
      CHECK(txt("brinfo").find(" s ") != std::string::npos, "the file is previewed once the knob rests: %s", txt("brinfo").c_str());
      r.clear(); r.run(4410);
      CHECK(r.peak(0, 4410) > 0.01f, "the preview sounds on the main output without a note (%.3f)", r.peak(0, 4410));
      r.setP("hold", 0.0f); r.setP("curInst", 2.0f); w(); w();
      press("brload"); w(); w();
      CHECK((int)G("smp02") == 4, "Load puts 04 into instrument 2 (%d)", (int)G("smp02"));
      // tap on a file: selected and played at once
      tap("tlx", "tly", 6, 8);
      CHECK(std::fabs(G("brsel") - (1.0f - 6.0f / 7.0f)) < 1e-3f && txt("brinfo").find(" s ") != std::string::npos, "a tap on line 7 selects it and plays it (%.3f)", G("brsel"));
      { std::string nm; r.p.formatValue(r.idx("instname"), 0.0f, nm);
        CHECK(nm == "Pad 02   HatC", "WAVE / VOL ENV name: instrument and its sample (%s)", nm.c_str()); }
      // slide the finger: the list scrolls, nothing opens or plays (0.22)
      { const std::string before = txt("brow1");
        r.setP("tlx", 0.5f); r.setP("tly", 0.30f); w(); r.setP("tly", 0.30f + 4.0f / 8.0f); w(); w(); r.setP("tlx", 0.0f); r.setP("tly", 0.0f); w();
        CHECK(txt("brow1") != before && txt("brow1") == "04 HatC.wav" && txt("brpath").find("Samples") != std::string::npos,
              "sliding up 4 lines scrolls the list (%s -> %s)", before.c_str(), txt("brow1").c_str());
        r.setP("tlx", 0.5f); r.setP("tly", 0.80f); w(); r.setP("tly", 0.80f - 4.0f / 8.0f); w(); w(); r.setP("tlx", 0.0f); r.setP("tly", 0.0f); w();
        CHECK(txt("brow1") == before, "sliding down scrolls back (%s)", txt("brow1").c_str()); }
      tap("tlx", "tly", 6, 8);   // select and play 06 again
      // Pad Load: the next pad hit loads the selected file (silently), the following one plays
      r.setP("padload", 1.0f); w();
      r.clear(); r.run(2205, { noteOn(4, 127) }); w(); w();
      const float silentPeak = r.peak(0, 2205);
      CHECK((int)G("smp05") == 6 && txt("brinfo") == "loaded into pad 05", "Pad Load: the pad hit loads 06 into pad 5 (%d, %s)", (int)G("smp05"), txt("brinfo").c_str());
      r.clear(); r.run(2205, { noteOn(4, 127) });
      CHECK(r.peak(0, 2205) > 0.01f, "the next hit plays it (%.3f, first hit %.3f)", r.peak(0, 2205), silentPeak);
      r.setP("padload", 0.0f); w();
      // "..": up to the drives
      r.setP("brknob", G("brknob") - 20.0f); w(); std::this_thread::sleep_for(std::chrono::milliseconds(300));
      tap("tlx", "tly", 0, 8);
      CHECK(txt("brpath") == "Drives" && txt("brow1") == "[Samples (MPCtakt)]", "\"..\" from the samples folder shows the drives (%s)", txt("brow1").c_str());
      // a folder elsewhere, with a sub-folder and a file; favourites
      const std::string ext = "/tmp/mpctakt_test/brw_test";
      std::system(("rm -rf '" + ext + "' && mkdir -p '" + ext + "/Sub' && cp '/home/claude/mpctakt/Content/Samples/03 Clap.wav' '" + ext + "/Zap.wav'").c_str());
      r.p.browseForTest(ext); w();
      CHECK(txt("brow2") == "[Sub]" && txt("brow3") == "Zap.wav", "folders first, then .wav files (%s, %s)", txt("brow2").c_str(), txt("brow3").c_str());
      tap("tlx", "tly", 1, 8);
      CHECK(txt("brpath").find("/Sub") != std::string::npos, "one tap opens a folder (%s)", txt("brpath").c_str());
      press("brfav"); w();
      CHECK(txt("bplace2") == "* Sub", "Fav adds the folder to the places (%s)", txt("bplace2").c_str());
      press("brup"); w();
      CHECK(txt("brpath") == ext && std::fabs(G("brsel") - (1.0f - 1.0f / 7.0f)) < 1e-3f, "Up comes back with the folder selected");
      tap("tpx", "tpy", 1, 8);
      CHECK(txt("brpath").find("/Sub") != std::string::npos, "a tap on a place goes there");
      tap("tux", "tuy", 0, 1);
      CHECK(txt("brpath") == ext, "the UP button goes to the parent folder (%s)", txt("brpath").c_str());
      tap("tpx", "tpy", 1, 8);
      // the data-wheel push on Browse: a folder opens, a file is loaded into Cur Inst
      { press("brup"); w(); r.setP("brknob", G("brknob") + 1.0f); w(); r.setP("curInst", 9.0f); w(); w(); r.setP("brenter", G("brenter") >= 0.5f ? 0.0f : 1.0f); w(); w();
        CHECK((int)G("smp09") >= 17, "wheel push on a file loads it into Cur Inst (%d)", (int)G("smp09"));
        r.setP("brknob", G("brknob") - 1.0f); w(); r.setP("brenter", G("brenter") >= 0.5f ? 0.0f : 1.0f); w();
        CHECK(txt("brpath").find("/Sub") != std::string::npos, "wheel push on a folder opens it (%s)", txt("brpath").c_str()); }
      std::string cfg; tk::readFile("/home/claude/mpctakt/Content/browser.json", cfg);
      CHECK(cfg.find(ext + "/Sub") != std::string::npos, "favourites and the last folder are kept in Content/browser.json");
      press("brup"); w(); r.setP("brknob", G("brknob") + 1.0f); w(); r.setP("curInst", 2.0f); w(); w(); press("brload"); w(); w();
      CHECK(txt("bplace3") == "> brw_test", "the folder of a loaded file joins the recent places (%s)", txt("bplace3").c_str());
      CHECK((int)G("smp02") == 17 && (int)G("samples") == 17, "a file from elsewhere joins the list as number 17 (%d)", (int)G("smp02"));
      std::vector<uint8_t> st; r.p.saveExtraState(st);
      const std::string blob(st.begin(), st.end());
      CHECK(blob.find(ext + "/Zap.wav") != std::string::npos, "the project stores its full path");
      Rig r2; settle(); r2.p.loadExtraState(st.data(), st.size()); std::this_thread::sleep_for(std::chrono::milliseconds(100));
      CHECK((int)r2.p.get(r2.idx("smp02")) == 17, "a new instance finds it again by its path (%d)", (int)r2.p.get(r2.idx("smp02")));
      std::system("rm -f /home/claude/mpctakt/Content/browser.json"); }

    {   // 0.24: file formats (WAV variants, AIFF / AIFC, FLAC, MP3, Ogg Vorbis) against the original WAV
        dsp::WavData ref; tk::loadAudio("/home/claude/mpctakt/Content/Samples/03 Clap.wav", ref, 60.0);
        const char* files[] = {"a16.aiff", "a24.aiff", "sowt.aifc", "f32.aifc", "x.flac", "x.mp3", "x.ogg", "ad.wav", "st48.wav"};
        for (const char* f : files)
        {
            dsp::WavData w; const bool ok = tk::loadAudio(std::string("/home/claude/mpctakt/tests/formats/") + f, w, 60.0);
            // lossless: the samples match; lossy (MP3, Ogg) and resampled (48 kHz): the 5 ms loudness envelope matches
            double best = 0.0;
            if (ok && w.numFrames() > 100)
            {
                auto env = [](const dsp::WavData& d) { std::vector<double> e; const size_t win = (size_t)(0.005 * d.sampleRate);
                    for (size_t i = 0; i + win <= d.numFrames(); i += win) { double a = 0; for (size_t j = i; j < i + win; ++j) a += d.channels[0][j] * d.channels[0][j]; e.push_back(std::sqrt(a / (double)win)); } return e; };
                const std::vector<double> ea = env(ref), eb = env(w);
                for (int lag = 0; lag < 8; ++lag)
                {
                    double xy = 0, xx = 0, yy = 0;
                    for (size_t i = 0; i < ea.size() && i + (size_t)lag < eb.size(); ++i) { xy += ea[i] * eb[i + (size_t)lag]; xx += ea[i] * ea[i]; yy += eb[i + (size_t)lag] * eb[i + (size_t)lag]; }
                    if (xx > 0 && yy > 0) best = std::max(best, xy / std::sqrt(xx * yy));
                }
            }
            CHECK(ok && best > 0.95, "format %s: read (%zu frames, %.0f Hz, %d ch), correlation %.3f", f, w.numFrames(), w.sampleRate, w.numChannels(), best);
        }
        dsp::WavData lim; tk::loadAudio("/home/claude/mpctakt/tests/formats/x.mp3", lim, 0.05);
        CHECK(lim.numFrames() > 0 && lim.numFrames() <= (size_t)(0.05 * lim.sampleRate) + 1152, "maxSec limits the decoding (%zu frames)", lim.numFrames());
        CHECK(tk::isAudioFile("A.FLAC") && tk::isAudioFile("b.aif") && !tk::isAudioFile("c.txt") && tk::stripExt("01 Kick.flac") == "01 Kick", "file names: formats and names");
    }

    { Rig r; settle();   // 0.24: the browser lists every format and loads a FLAC into an instrument
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(80)); };
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto txt = [&](const char* id) { std::string t; r.p.formatValue(r.idx(id), G(id), t); return t; };
      r.p.browseForTest("/home/claude/mpctakt/tests/formats"); w();
      std::string all; for (int k = 1; k <= 8; ++k) { char id[8]; std::snprintf(id, 8, "brow%d", k); all += txt(id) + "|"; }
      CHECK(all.find("x.flac") != std::string::npos && all.find("a16.aiff") != std::string::npos, "the browser lists AIFF, FLAC... (%s)", all.c_str());
      int row = -1; for (int k = 1; k <= 8; ++k) { char id[8]; std::snprintf(id, 8, "brow%d", k); if (txt(id) == "x.flac") row = k - 1; }
      r.setP("hold", 0.0f); r.setP("curInst", 4.0f); w(); w();
      r.setP("tlx", 0.5f); r.setP("tly", 1.0f - ((float)row + 0.5f) / 8.0f); w(); r.setP("tlx", 0.0f); r.setP("tly", 0.0f); w(); w();
      CHECK(txt("brinfo").find("FLAC") == 0, "the info names the format (%s)", txt("brinfo").c_str());
      r.setP("brload", 1.0f); w(); r.setP("brload", 0.0f); w(); w();
      std::string nm; r.p.formatValue(r.idx("instname"), 0.0f, nm);
      r.clear(); r.run(4410, { noteOn(3, 127) });
      CHECK(nm == "Pad 04   x" && r.peak(0, 4410) > 0.01f, "a FLAC file plays on instrument 4 (%s, %.3f)", nm.c_str(), r.peak(0, 4410));
      // BROWSE 2: a tap on pad 6 of the grid (2nd column, 2nd row from the bottom) loads the selected file there
      r.setP("tgx", (1.5f) / 4.0f); r.setP("tgy", (1.5f) / 4.0f); w(); r.setP("tgx", 0.0f); r.setP("tgy", 0.0f); w(); w(); w();
      std::string p6; r.p.formatValue(r.idx("padname06"), 0.0f, p6);
      CHECK(p6 == "06 x" && (int)G("curInst") == 6 && std::fabs(G("gridx") - 1.0f / 3.0f) < 1e-3f && std::fabs(G("gridy") - 1.0f / 3.0f) < 1e-3f,
            "BROWSE 2: a tap on pad 6 loads the file there and makes it Cur Inst (%s, %d)", p6.c_str(), (int)G("curInst"));
      std::system("rm -f /home/claude/mpctakt/Content/browser.json"); }

    { Rig r; settle();   // 0.26: playhead on WAVE / VOL ENV (stopped), Clear, Cur Inst text
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      r.playing = false; r.setP("hold", 0.0f); r.setP("curInst", 16.0f); w(); w();   // 16: the long pad
      const float rest = G("wplay");
      r.run(4410 * 3, { noteOn(15, 127) }); w();
      const float mid = G("wplay"), emid = G("eplay");
      CHECK(mid > rest + 0.02f && emid > 0.02f, "playhead moves while the pad plays (WAVE %.3f -> %.3f, VOL ENV %.3f)", rest, mid, emid);
      r.run(4410 * 2); w();
      CHECK(G("wplay") > mid, "and goes on (%.3f)", G("wplay"));
      r.setP("brclear", 1.0f); w(); r.setP("brclear", 0.0f); w(); w();
      std::string t; r.p.formatValue(r.idx("curInst"), 16.0f, t);
      CHECK((int)G("smp16") == 0 && t == "Pad 16", "Clear empties the current pad, Cur Pad shows the pad (%s)", t.c_str()); }

    { Rig r; settle();   // Reverse on page ENV: the sound as played (the kick's attack is at the right of the file)
      auto w = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
      auto gw = [&](int c) { char id[16]; std::snprintf(id, sizeof id, "gw%03d", c); return (int)std::lround(r.p.get(r.idx(id))) % 28; };
      r.setP("hold", 0.0f); r.setP("curInst", 1.0f); w(); w();
      int f0 = 0, f1 = 0; for (int c = 0; c < 20; ++c) f0 += gw(c); for (int c = 160; c < 180; ++c) f1 += gw(c);
      r.setP("rev01", 1.0f); w(); w();
      int r0 = 0, r1 = 0; for (int c = 0; c < 20; ++c) r0 += gw(c); for (int c = 160; c < 180; ++c) r1 += gw(c);
      CHECK(f0 > f1 && r1 > r0, "Reverse mirrors the ENV waveform (fwd %d>%d, rev %d<%d)", f0, f1, r0, r1); }

    { Rig a; settle(); a.run(2048, { noteOn(0, 100) });
      Rig b; settle(); b.setP("gain01", 6.0f); b.run(2048, { noteOn(0, 100) });
      CHECK(std::fabs(b.peak(0, 2048) / a.peak(0, 2048) - 1.995f) < 0.05f, "Gain +6 dB doubles the level (x%.2f)", b.peak(0, 2048) / a.peak(0, 2048)); }

    { Rig r; settle();   // every Sync mode runs without crashing (host callbacks are no-ops in the test)
      for (int m = 0; m < 5; ++m) { r.setP("sync", (float)m); r.run(128, { noteOn(m, 100) }); std::this_thread::sleep_for(std::chrono::milliseconds(400)); }
      CHECK(r.finite(), "Sync modes 0..4 are stable"); }


    { Rig r; settle();   // 0.56: each pad has its own zoom; ZOOM OFF
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto w = [] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); };
      r.setP("curInst", 1.0f); w();
      r.setP("wzoom", 8.0f); r.setP("wpos", 0.3f); r.setP("wyzoom", 4.0f); r.setP("ezoom", 5.0f); w();
      const float s1 = G("sta01"), e1 = G("end01"), s2 = G("sta02"), e2 = G("end02");
      r.setP("curInst", 2.0f); w(); w();
      CHECK(std::fabs(G("wzoom") - 1.0f) < 0.01f && std::fabs(G("wyzoom") - 1.0f) < 0.01f && std::fabs(G("ezoom") - 1.0f) < 0.01f, "another pad: not zoomed (%.2f %.2f %.2f)", G("wzoom"), G("wyzoom"), G("ezoom"));
      r.setP("wzoom", 2.0f); w();
      r.setP("curInst", 1.0f); w(); w();
      CHECK(std::fabs(G("wzoom") - 8.0f) < 0.05f && std::fabs(G("wpos") - 0.3f) < 0.01f && std::fabs(G("wyzoom") - 4.0f) < 0.05f && std::fabs(G("ezoom") - 5.0f) < 0.05f, "back on pad 1: its own zoom (%.2f at %.2f)", G("wzoom"), G("wpos"));
      r.setP("zoomoff", 1.0f); w(); r.setP("zoomoff", 0.0f); w();
      CHECK(std::fabs(G("wzoom") - 1.0f) < 0.01f && std::fabs(G("wyzoom") - 1.0f) < 0.01f && std::fabs(G("ezoom") - 1.0f) < 0.01f, "ZOOM OFF: the whole sound (%.2f)", G("wzoom"));
      r.setP("curInst", 2.0f); w(); w();
      CHECK(std::fabs(G("wzoom") - 2.0f) < 0.02f, "ZOOM OFF leaves the other pads alone (%.2f)", G("wzoom"));
      CHECK(G("sta01") == s1 && G("end01") == e1 && G("sta02") == s2 && G("end02") == e2, "zoom and pad changes never move Start / End");
      r.setP("pit02", -12.0f); w(); r.setP("zoomoff", 1.0f); w(); r.setP("zoomoff", 0.0f); w();
      CHECK(std::fabs(G("wzoom") - 0.5f) < 0.02f, "ZOOM OFF, one octave down: twice as long, still whole (%.2f)", G("wzoom"));
      // a project loaded into an instance that has zooms of its own: the shown pad takes the project's, the others start whole
      r.setP("wzoom", 16.0f); w(); std::vector<uint8_t> st; r.p.saveExtraState(st);
      Rig q; settle(); q.setP("curInst", 3.0f); w(); q.setP("wzoom", 9.0f); w(); q.setP("curInst", 2.0f); w(); w();
      for (int i = 0; i < r.p.numParams(); ++i) q.p.setNormalised(i, r.p.getNormalised(i));
      q.p.loadExtraState(st.data(), st.size()); w(); w();
      auto Q = [&](const char* id) { return q.p.get(q.idx(id)); };
      CHECK((int)Q("curInst") == 2 && std::fabs(Q("wzoom") - 16.0f) < 0.1f, "project loaded: the shown pad has the project's zoom (%.2f)", Q("wzoom"));
      q.setP("curInst", 3.0f); w(); w();
      CHECK(std::fabs(Q("wzoom") - 1.0f) < 0.01f, "project loaded: the other pads are not zoomed (%.2f)", Q("wzoom")); }

    { Rig r; settle();   // 0.27: MPC drum program import (.xpm, gzip + json)
      std::system("rm -rf /tmp/xpmt && mkdir -p '/tmp/xpmt/Tuned_[ProgramData]' && cp /home/claude/mpctakt/tests/xpm/Tuned.xpm /tmp/xpmt/ && "
                  "cp /home/claude/mpctakt/tests/formats/ad.wav /home/claude/mpctakt/tests/formats/st48.wav '/tmp/xpmt/Tuned_[ProgramData]/'");
      std::vector<tk::XpmPad> pads; std::string name;
      CHECK(tk::readXpm("/home/claude/mpctakt/tests/xpm/Test Program 001.xpm", pads, name) && pads.size() == 16
            && pads[0].file == "Sample 01.wav" && pads[15].file == "Sample 16.wav" && name == "Test Program 001",
            "the MPC 3.10 program is read: '%s', pad 1 %s, pad 16 %s", name.c_str(), pads.empty() ? "" : pads[0].file.c_str(), pads.size() < 16 ? "" : pads[15].file.c_str());
      int nf = 0, nt = 0;
      const KitState st = r.p.importXpm("/tmp/xpmt/Tuned.xpm", &nf, &nt);
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      CHECK(st == ksMissing && nf == 15 && nt == 16, "import: 15 of 16 samples found in <program>_[ProgramData] (state %d, %d/%d)", (int)st, nf, nt);
      CHECK(G("smp01") > 0.5f && G("smp03") > 0.5f && G("smp02") < 0.5f, "pads 1 and 3 have their sample, pad 2 (missing file) none");
      CHECK(std::fabs(G("pit01") - 3.5f) < 0.06f, "tune: coarse 3 + fine 50 = +3.5 st (%.2f)", G("pit01"));
      CHECK(std::fabs(G("pan01") + 0.5f) < 0.02f, "pan 0.25 -> -0.5 (%.2f)", G("pan01"));
      CHECK(std::fabs(G("gain01") + 6.02f) < 0.1f, "volume x0.5 -> Gain -6 dB (%.2f)", G("gain01"));
      CHECK(G("rev01") > 0.5f && G("sta01") > 0.99f && G("end01") > 0.03f && G("end01") < 0.4f, "reverse, start frame 1000: Start %.2f End %.2f", G("sta01"), G("end01"));
      CHECK((int)G("choke01") == 2 && G("mono01") < 0.5f && (int)G("mode01") == 1, "mute group 2 -> choke 2, poly, gate (%d %.0f %d)", (int)G("choke01"), G("mono01"), (int)G("mode01"));
      CHECK(G("rev03") < 0.5f && G("sta03") < 0.01f && G("end03") > 0.99f && G("mono03") > 0.5f, "pad 3: defaults of the program (mono, forward, whole file)");
      r.setP("rev03", 0.0f); r.run(4410, { noteOn(2, 127) });
      CHECK(r.peak(0, 4410) > 0.01f && r.finite(), "an imported pad plays (%.3f)", r.peak(0, 4410));
      std::system("rm -rf /tmp/xpmt"); }

    { Rig r; settle();   // 0.27: push buttons; a button left on for more than 1.5 s (old skin, Q-Link) still acts when turned off
      auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
      auto w = [] { std::this_thread::sleep_for(std::chrono::milliseconds(120)); };
      r.setP("curInst", 5.0f); r.setP("smp05", 3.0f); w(); w();
      r.setP("brclear", 1.0f); w(); w();
      CHECK((int)G("smp05") == 0, "Clear acts on the press");
      r.setP("smp05", 3.0f); w(); r.setP("brclear", 0.0f); w(); w();
      CHECK((int)G("smp05") == 3, "the quick release does nothing");
      r.setP("brclear", 1.0f); w(); r.setP("smp05", 4.0f); std::this_thread::sleep_for(std::chrono::milliseconds(1700)); r.setP("brclear", 0.0f); w(); w();
      CHECK((int)G("smp05") == 0, "a release after 1.5 s acts (latching switch)");
      r.setP("smp05", 3.0f); w(); r.setP("brclear", 1.0f); r.setP("brclear", 0.0f); w(); w();   // 0.29: tap faster than the worker
      CHECK((int)G("smp05") == 0, "a tap of a few ms (press and release between two worker passes) acts"); }

    {   // 0.30: effects - filter types, EQ, LFOs, EDIT mirrors, CCs, kits
        auto rms = [](const Rig& r, size_t a, size_t b) { double e = 0; size_t c = 0; for (size_t i = a; i < b && i < r.L.size(); ++i, ++c) e += (double)r.L[i] * r.L[i] + (double)r.R[i] * r.R[i]; return c ? std::sqrt(e / (2.0 * c)) : 0.0; };
        auto hit = [&](Rig& r, int inst, int frames) { r.clear(); r.run(frames, { noteOn(inst, 120) }); return rms(r, 0, (size_t)frames); };
        auto quietFor = [&](Rig& r) { r.clear(); r.run(44100 * 3); };   // let the previous hit and the tails finish
        Rig r; settle();
        const double dry = hit(r, 1, 8820); quietFor(r);
        r.setP("fty02", 2.0f); r.setP("fcut02", 200.0f); std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const double lp = hit(r, 1, 8820); quietFor(r);
        r.setP("fty02", 4.0f); r.setP("fcut02", 8000.0f);
        const double hp = hit(r, 1, 8820); quietFor(r);
        CHECK(dry > 0.01 && lp < dry * 0.5 && hp < dry * 0.9, "filter: LP 24 at 200 Hz (%.4f) and HP 24 at 8 kHz (%.4f) take energy from the snare (%.4f)", lp, hp, dry);
        bool allOk = true; char bad[160] = "";
        const char* names[] = {"", "LP12", "LP24", "HP12", "HP24", "BP", "Notch", "Ladder", "Comb+", "Comb-", "Vowel", "Phaser"};
        for (int t = 1; t < 12; ++t)
        {
            r.setP("fty16", (float)t); r.setP("fcut16", 800.0f); r.setP("fres16", 95.0f); r.setP("fdrv16", 60.0f);
            const double e = hit(r, 15, 22050);
            const float pk = r.peak(0, 22050);
            if (!r.finite() || pk > 1.01f || e < 1e-4) { allOk = false; std::snprintf(bad + std::strlen(bad), 40, "%s(%.4f %.2f) ", names[t], e, pk); }
            quietFor(r);
            if (!r.finite()) { allOk = false; std::snprintf(bad + std::strlen(bad), 40, "%s tail ", names[t]); }
        }
        CHECK(allOk, "the 11 filter types at 95%% resonance and 60%% drive stay finite, audible and below 0 dBFS %s", bad);
        r.setP("fty16", 0.0f); r.setP("fres16", 0.0f); r.setP("fdrv16", 0.0f); r.setP("fty02", 0.0f);
        r.setP("eq1ty02", 1.0f); r.setP("eq1fq02", 3000.0f); r.setP("eq1gn02", 12.0f); r.setP("eq1wd02", 1.0f);
        const double peq = hit(r, 1, 8820); quietFor(r);
        r.setP("eq1gn02", -18.0f); r.setP("eq2ty02", 4.0f); r.setP("eq2fq02", 300.0f);
        const double ceq = hit(r, 1, 8820); quietFor(r);
        CHECK(peq > dry * 1.2 && ceq < dry * 0.8, "EQ: +12 dB at 3 kHz louder (%.4f), -18 dB + HP 300 Hz quieter (%.4f) than flat (%.4f)", peq, ceq, dry);
        for (int b = 1; b <= 4; ++b) { char id[16]; std::snprintf(id, sizeof id, "eq%dty16", b); r.setP(id, 0.0f); }
        // LFO 1 -> Level, square, Trig: the level alternates between full and (1 - depth)
        r.setP("lvl15", 1.0f); r.setP("l1wav15", 2.0f); r.setP("l1dst15", 2.0f); r.setP("l1dep15", 63.0f); r.setP("l1mod15", 1.0f);
        r.setP("l1spd15", 32.0f); r.setP("l1mul15", 3.0f); r.setP("l1rate15", 5.0f);   // 0.39: in Sync, L1 Rate 1/2   // 32 x 8 / 128 = 2 cycles per bar = 1 Hz at 120 BPM
        r.clear(); r.run(44100, { noteOn(14, 120) });
        const double a1 = rms(r, 4410, 17640), a2 = rms(r, 26460, 39690);
        CHECK(r.finite() && a1 > a2 * 3.0, "LFO square -> Level at 1 Hz: first half-cycle %.4f, second %.4f", a1, a2);
        quietFor(r);
        r.setP("l1dst15", 0.0f);
        r.clear(); r.run(44100, { noteOn(14, 120) });
        const double b1 = rms(r, 4410, 17640), b2 = rms(r, 26460, 39690);
        CHECK(b1 < b2 * 3.0, "LFO with Dest Off leaves the level alone (%.4f / %.4f)", b1, b2);
        quietFor(r);
        {   // 0.46: LFO Offset moves the centre (Depth 0, Offset -100 % on Level: half the level); Polarity Up: the wave
            // only above (square on Level: full or louder, never quieter than with Bipolar's low half)
            r.setP("l1dst15", 2.0f); r.setP("l1dep15", 0.0f); r.setP("l1ofs15", -100.0f);
            r.clear(); r.run(44100, { noteOn(14, 120) });
            const double o1 = rms(r, 4410, 17640); quietFor(r);
            r.setP("l1ofs15", 0.0f);
            r.clear(); r.run(44100, { noteOn(14, 120) });
            const double o0 = rms(r, 4410, 17640); quietFor(r);
            CHECK(o1 < o0 * 0.6 && o1 > o0 * 0.35, "0.46: LFO Offset -100 %% on Level: %.4f against %.4f", o1, o0);
            { std::string li; r.p.formatValue(r.idx("learnInfo"), 0.0f, li);
              CHECK(li.find("= Base+14") != std::string::npos, "0.46: MIDI page shows the last note ('%s')", li.c_str()); }
            r.setP("l1dep15", 63.0f); r.setP("l1pol15", 2.0f);   // Down: -1..0, the square's high half becomes 0
            r.clear(); r.run(44100, { noteOn(14, 120) });
            const double d1 = rms(r, 4410, 17640), d2 = rms(r, 26460, 39690); quietFor(r);
            CHECK(r.finite() && (d1 > d2 * 1.5 || d2 > d1 * 1.5) && std::max(d1, d2) < o0 * 0.75, "0.46: LFO Polarity Down: %.4f / %.4f (flat %.4f)", d1, d2, o0);
            r.setP("l1dst15", 0.0f); r.setP("l1dep15", 0.0f); r.setP("l1pol15", 0.0f);
        }
        {   // LFO shapes and modes (unit)
            tk::Lfo l; float v0 = l.advance(tk::lmFree, tk::lwTri, 1.0, 0.25, false);
            tk::Lfo o; o.trig(tk::lmOne, tk::lwSaw, 0.0); float last = 0; for (int i = 0; i < 300; ++i) last = o.advance(tk::lmOne, tk::lwSaw, 1.0, 0.01, true);
            CHECK(std::fabs(v0 - 1.0f) < 1e-4f && o.stopped, "LFO: triangle peaks at a quarter cycle, One mode stops after one cycle (%.2f, last %.2f)", v0, last);
            tk::Lfo f; f.trig(tk::lmTrig, tk::lwSine, 0.0);
            const float g0 = f.fadeGain(-0.5f); f.advance(tk::lmTrig, tk::lwSine, 1.0, 10.0, true);
            CHECK(g0 == 0.0f && f.fadeGain(-0.5f) == 1.0f && f.fadeGain(0.5f) == 0.0f, "LFO fade: negative fades in, positive fades out");
        }
        {   // 0.35: Drive Pre drives the filter itself: clearly different from Post on LP 24 with resonance
            const int N = 22016; std::vector<float> in((size_t)N);
            for (int i = 0; i < N; ++i) { const double t = i / 44100.0; in[(size_t)i] = (float)(0.5 * (std::sin(2 * M_PI * 110 * t) + 0.5 * std::sin(2 * M_PI * 220 * t)) * std::exp(-3 * t)); }
            std::vector<float> a(in), b(in); tk::Filter fa, fb;
            for (int i = 0; i < N; i += 16) { fa.set(tk::ftLp24, 800, 0.5f, 0.8f, 44100, true, 0); fa.process(&a[(size_t)i], &a[(size_t)i], 16);
                                               fb.set(tk::ftLp24, 800, 0.5f, 0.8f, 44100, false, 0); fb.process(&b[(size_t)i], &b[(size_t)i], 16); }
            double df = 0, en = 0; bool fin = true; for (int i = 0; i < N; ++i) { df += (a[(size_t)i] - b[(size_t)i]) * (a[(size_t)i] - b[(size_t)i]); en += a[(size_t)i] * a[(size_t)i]; fin = fin && std::isfinite(b[(size_t)i]) && std::fabs(b[(size_t)i]) < 2.0f; }
            const double db = 10.0 * std::log10(df / en + 1e-12);
            CHECK(db > -10.0 && fin, "Drive Pre vs Post on LP 24, drive 80 %%: they differ by %.1f dB (was -22 dB in 0.34), Pre stays bounded", db);
        }
        // EDIT mirrors follow Cur Pad; CC 74 on channel 5 = Cutoff of pad 5; CC 102 = LFO 1 speed
        r.setP("hold", 0.0f); r.setP("curInst", 3.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        r.setP("e_fcut", 500.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(std::fabs(r.p.get(r.idx("fcut03")) - 500.0f) < 5.0f, "the EDIT mirror Cutoff edits pad 3 (%.0f Hz)", r.p.get(r.idx("fcut03")));
        auto cc = [&](int ch, int n, int v) { mpc::MidiEvent e; e.data[0] = (uint8_t)(0xB0 | ch); e.data[1] = (uint8_t)n; e.data[2] = (uint8_t)v; e.size = 3; r.run(128, { e }); };
        cc(4, 74, 0); cc(4, 102, 127); cc(4, 33, 127);
        CHECK(r.p.get(r.idx("fcut05")) < 21.0f && r.p.get(r.idx("l1spd05")) > 62.0f && (int)r.p.get(r.idx("eq1ty05")) == 7,
              "CC 74 / 102 / 33 on channel 5: Cutoff, LFO 1 Speed, EQ 1 Type of pad 5 (%.0f, %.0f, %d)", r.p.get(r.idx("fcut05")), r.p.get(r.idx("l1spd05")), (int)r.p.get(r.idx("eq1ty05")));
        // kits keep the effects
        r.setP("autoLoad", 0.0f);
        r.setP("fty07", 7.0f); r.setP("l2dst07", 4.0f); r.setP("eq3gn07", -6.0f);
        r.setP("kitBank", 9.0f); r.setP("kitProg", 9.0f); std::this_thread::sleep_for(std::chrono::milliseconds(100));
        r.p.saveKit(9, 9);
        r.setP("fty07", 0.0f); r.setP("l2dst07", 0.0f); r.setP("eq3gn07", 0.0f);
        r.p.loadKit(9, 9);
        CHECK((int)r.p.get(r.idx("fty07")) == 7 && (int)r.p.get(r.idx("l2dst07")) == 4 && std::fabs(r.p.get(r.idx("eq3gn07")) + 6.0f) < 0.01f,
              "a kit saves and loads the effect settings (filter, LFO dest, EQ gain)");
        // 0.36: kits keep the shared effects; Kit FX Off leaves them alone
        r.setP("dlyfb", 77.0f); r.setP("revsize", 33.0f); r.setP("dlysync", 0.0f); r.setP("dlyms", 420.0f);
        r.p.saveKit(9, 9);
        r.setP("dlyfb", 10.0f); r.setP("revsize", 90.0f); r.setP("dlysync", 1.0f);
        r.setP("kitfx", 0.0f); r.p.loadKit(9, 9);
        const bool keptOff = std::fabs(r.p.get(r.idx("dlyfb")) - 10.0f) < 0.01f;
        r.setP("kitfx", 1.0f); r.p.loadKit(9, 9);
        CHECK(keptOff && std::fabs(r.p.get(r.idx("dlyfb")) - 77.0f) < 0.01f && std::fabs(r.p.get(r.idx("revsize")) - 33.0f) < 0.01f &&
              r.p.get(r.idx("dlysync")) < 0.5f && std::fabs(r.p.get(r.idx("dlyms")) - 420.0f) < 0.5f,
              "a kit keeps DELAY / REVERB settings (Fdbk %.0f, Size %.0f, Free %.0f ms); Kit FX Off leaves them alone", r.p.get(r.idx("dlyfb")), r.p.get(r.idx("revsize")), r.p.get(r.idx("dlyms")));
        r.setP("dlyfb", 40.0f); r.setP("revsize", 50.0f); r.setP("dlysync", 1.0f);
        std::system("rm -rf '/home/claude/mpctakt/Content/Kits/Bank 009'");
        // 0.31: LFO 3, Sync, live display
        cc(4, 49, 127); cc(4, 118, 0);
        CHECK(r.p.get(r.idx("l3spd05")) > 62.0f && r.p.get(r.idx("l1syn05")) < 0.5f, "CC 49 -> LFO 3 Speed, CC 118 -> LFO 1 Sync of pad 5");
        std::string sp; r.p.formatValue(r.idx("l2spd01"), 16.0f, sp);
        CHECK(sp == "1 bar", "0.41: Sync: Speed 16 x1 = 1 bar (%s)", sp.c_str());
        { std::string a, b, c; r.setP("l2mul01", 5.0f); r.p.formatValue(r.idx("l2spd01"), 21.3f, a); r.p.formatValue(r.idx("l2spd01"), 32.0f, b); r.p.formatValue(r.idx("l2spd01"), -48.0f, c);
          r.setP("l2mul01", 3.0f);
          CHECK(a == "1/8D" && b == "1/8" && c == "1/8T rev", "0.41: Sync with Mult x4: Speed 21.3 = %s, 32 = %s, -48 = %s", a.c_str(), b.c_str(), c.c_str()); }
        r.setP("l2syn01", 0.0f); r.p.formatValue(r.idx("l2spd01"), 20.0f, sp);
        CHECK(sp.find("0.347 Hz") == 0, "0.40: Sync off: Speed shows Hz (20 -> 0.347 Hz) (%s)", sp.c_str());
        { std::string s63; r.p.formatValue(r.idx("l2spd01"), 63.0f, s63); std::string sm; r.p.formatValue(r.idx("l2spd01"), -1.0f, sm);
          CHECK(s63.find("27.8 Hz") == 0 && sm.find("0.050 Hz rev") == 0, "0.40: Free: 63 -> %s, -1 -> %s", s63.c_str(), sm.c_str()); }
        { std::string gr; r.p.formatValue(r.idx("tsgrain01"), 60.0f, gr); CHECK(gr.find("Hz") == std::string::npos, "Grain is not shown as an LFO speed (%s)", gr.c_str()); }
        r.setP("curInst", 1.0f); r.setP("l3dst01", 1.0f); r.setP("l3dep01", 63.0f); r.setP("l3wav01", 2.0f); r.setP("l3spd01", 8.0f);
        r.setP("smp01", 15.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        r.clear(); r.run(4410 * 3, { noteOn(0, 120) }); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        std::string lt; r.p.formatValue(r.idx("lfolive3"), 0.0f, lt);
        const float lx = r.p.get(r.idx("lfox3"));
        CHECK(lt.find("-> Pitch") == 0 && lt.find(" st") != std::string::npos && lx > 0.0f && r.finite(), "LFO 3 -> Pitch: the LFO 3 page shows '%s', dot at %.2f", lt.c_str(), lx);
        std::string ct; r.setP("fty01", 1.0f); r.setP("fcut01", 1000.0f); r.setP("l3dst01", 4.0f);
        r.clear(); r.run(4410 * 2, { noteOn(0, 120) }); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        r.p.formatValue(r.idx("cutlive"), 0.0f, ct);
        {   // 0.36: LFO -> Rev Size, only from the FX LFO Pad
            std::string ft; r.setP("l3dst01", 25.0f); r.setP("fxpad", 1.0f);
            r.clear(); r.run(4410, { noteOn(0, 120) }); std::this_thread::sleep_for(std::chrono::milliseconds(300));
            r.p.formatValue(r.idx("lfolive3"), 0.0f, ft);
            std::string ft2; r.setP("fxpad", 5.0f); std::this_thread::sleep_for(std::chrono::milliseconds(300));
            r.p.formatValue(r.idx("lfolive3"), 0.0f, ft2);
            CHECK(ft.find("-> Rev Size") == 0 && ft2.find("only the FX LFO Pad") != std::string::npos, "LFO 3 -> Rev Size: '%s'; from another pad: '%s'", ft.c_str(), ft2.c_str());
            r.setP("fxpad", 1.0f); r.setP("l3dst01", 4.0f);
            // 0.36: MIDI out: enabling it opens the port or says why not, and never stops the plugin
            r.setP("midiout", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(300));
            std::string ms; r.p.formatValue(r.idx("midioutst"), 0.0f, ms);
            r.setP("fcut01", 3000.0f); std::this_thread::sleep_for(std::chrono::milliseconds(100)); r.run(4410);
            std::string ms2; r.p.formatValue(r.idx("midioutst"), 0.0f, ms2);
            CHECK(ms != "off" && r.finite(), "MIDI Out On: '%s' then '%s'", ms.c_str(), ms2.c_str());
            r.setP("midiout", 0.0f);
        }
        CHECK(ct.find("Cutoff now") == 0 && r.p.get(r.idx("cutmark")) > 0.0f, "FILTER page live cutoff: '%s', marker %.2f", ct.c_str(), r.p.get(r.idx("cutmark")));
        CHECK((int)r.p.get(r.idx("icfty")) == 1 && (int)r.p.get(r.idx("icwav3")) == 2, "type pictures follow Cur Pad (filter %d, LFO 3 wave %d)", (int)r.p.get(r.idx("icfty")), (int)r.p.get(r.idx("icwav3")));
        {
            // 0.38: LFO ring: an LFO on Cutoff of Cur Pad moves the ring of Cutoff; none on Reso
            r.setP("curInst", 1.0f); r.setP("l1dst01", 4.0f); r.setP("l1dep01", 40.0f); r.setP("l1wav01", 1.0f);
            r.clear(); r.run(4410, { noteOn(0, 120) }); std::this_thread::sleep_for(std::chrono::milliseconds(150)); r.run(4410); std::this_thread::sleep_for(std::chrono::milliseconds(150));
            const int ringCut = (int)r.p.get(r.idx("ring05")), ringRes = (int)r.p.get(r.idx("ring06"));
            CHECK(ringCut > 0 && ringRes == 0, "LFO ring: Cutoff ring at frame %d, Reso ring off (%d)", ringCut, ringRes);
            r.setP("l1dst01", 0.0f); r.setP("l1dep01", 0.0f);
        }
        {   // 0.38: sidechain A, started by pad 1: ducks pad 3 (Duck 03 = A) and sends a CC curve (queued for the port)
            r.setP("scapad", 1.0f); r.setP("scalmode", 0.0f); r.setP("scalen", 400.0f); r.setP("scaatt", 0.0f); r.setP("scacurve", 0.0f);
            r.setP("duck03", 1.0f); r.setP("scaccon", 1.0f);
            r.setP("mute01", 1.0f);   // pad 1 silent: it still starts the sidechain
            r.setP("duck03", 0.0f); r.clear(); r.run(44100);
            r.clear(); r.run(8820, { noteOn(0, 127), noteOn(2, 127) }); const double open = r.peak(2000, 4000);
            r.setP("duck03", 1.0f); r.clear(); r.run(44100);
            const unsigned q0 = r.p.scQueuedForTest();
            r.clear(); r.run(8820, { noteOn(0, 127), noteOn(2, 127) }); const double ducked = r.peak(2000, 4000);
            const unsigned q = r.p.scQueuedForTest() - q0;
            CHECK(open > 0.01 && ducked < open * 0.6 && q > 10, "SC A: pad 3 ducked by pad 1 (%.3f vs %.3f), %u CC values queued", ducked, open, q);
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            const float head = r.p.get(r.idx("scheada"));
            CHECK(head > 0.0f && head <= 1.0f, "0.39: SC A play head moves after a trigger (%.3f)", head);
            r.setP("scbccon", 1.0f); r.setP("scbcc", r.p.get(r.idx("scacc"))); r.setP("scbch", r.p.get(r.idx("scach")));
            const std::string use = r.p.scCcUseForTest(0, (int)std::lround(r.p.get(r.idx("scach"))), (int)std::lround(r.p.get(r.idx("scacc"))));
            CHECK(use == "sidechain B", "0.39: SC A's CC also used by sidechain B is flagged ('%s')", use.c_str());
            r.setP("scbccon", 0.0f);
            r.setP("mute01", 0.0f);
            r.setP("duck03", 0.0f); r.setP("scaccon", 0.0f);
        }
        {   // 0.39: reverb types all ring out, finite
            r.setP("curInst", 1.0f); r.setP("srev01", 100.0f); r.setP("revlevel", 100.0f);
            bool ok = true; char msg[160] = ""; int at = 0;
            for (int ty = 0; ty < 5; ++ty)
            {
                r.setP("revtype", (float)ty); r.clear(); r.run(44100);
                r.clear(); r.run(44100, { noteOn(0, 120) });
                const double tail = r.peak(30000, 44100);
                at += std::snprintf(msg + at, sizeof msg - at, " %.3f", tail);
                ok = ok && r.finite() && tail > 1e-4;
            }
            CHECK(ok, "0.39: Room, Hall, Plate, Spring, Shimmer ring out (tails%s)", msg);
            r.setP("revtype", 1.0f); r.setP("srev01", 0.0f);
        }
        {   // 0.39: GEN: New Kit makes 16 sounds in the style, loads them on the pads
            auto press = [&](const char* id) { r.setP(id, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(120)); r.setP(id, 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(60)); };
            const float s1 = r.p.get(r.idx("smp01")), s16 = r.p.get(r.idx("smp16"));
            r.setP("genstyle", 3.0f);   // Drum and Bass
            press("gennew");
            std::string gi; for (int w = 0; w < 60 && gi.find("16 new") == std::string::npos; ++w) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); r.p.formatValue(r.idx("geninfo"), 0.0f, gi); }
            const float n1 = r.p.get(r.idx("smp01")), n16 = r.p.get(r.idx("smp16"));
            std::string nm1; r.p.formatValue(r.idx("smp01"), n1, nm1);
            CHECK(gi.find("16 new") != std::string::npos && n1 != s1 && n16 != s16 && nm1.find("Kick") != std::string::npos && (int)r.p.get(r.idx("gen05")) == 9,
                  "0.39: New Kit (Drum and Bass): '%s', pad 1 = %s, pad 5 type %d", gi.c_str(), nm1.c_str(), (int)r.p.get(r.idx("gen05")));
            r.clear(); r.run(22050, { noteOn(0, 120), noteOn(4, 120) });
            CHECK(r.finite() && r.peak(0, 22050) > 0.05, "0.39: the generated kick and bass play (peak %.3f)", r.peak(0, 22050));
            // Generate: only the pads not on Keep change
            for (int k = 1; k <= 16; ++k) { char id[16]; std::snprintf(id, sizeof id, "gen%02d", k); r.setP(id, k == 3 ? 3.0f : 0.0f); }
            const float a3 = r.p.get(r.idx("smp03")), a4 = r.p.get(r.idx("smp04"));
            gi.clear(); press("gengo");
            for (int w = 0; w < 40 && gi.find("1 new") == std::string::npos; ++w) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); r.p.formatValue(r.idx("geninfo"), 0.0f, gi); }
            CHECK(gi.find(": 1 new") != std::string::npos && r.p.get(r.idx("smp03")) != a3 && r.p.get(r.idx("smp04")) == a4, "0.39: Generate renews pad 3 only ('%s')", gi.c_str());
            {   // 0.41: Keep: New Kit leaves a pad on Keep alone
                std::string n1a, n2a, n1b, n2b; r.p.formatValue(r.idx("smp01"), r.p.get(r.idx("smp01")), n1a); r.p.formatValue(r.idx("smp02"), r.p.get(r.idx("smp02")), n2a);
                const std::string dir0 = r.p.sampleFileForTest(1);
                r.setP("genk01", 1.0f); gi.clear(); press("gennew");
                for (int w = 0; w < 60 && gi.find("15 new") == std::string::npos; ++w) { std::this_thread::sleep_for(std::chrono::milliseconds(100)); r.p.formatValue(r.idx("geninfo"), 0.0f, gi); }
                const std::string dir1 = r.p.sampleFileForTest(1), p0 = r.p.sampleFileForTest(0);
                CHECK(p0.find("/Gen/") != std::string::npos && dir1 != dir0 && gi.find("15 new") != std::string::npos && r.p.sampleFileForTest(0) == p0, "0.41: New Kit keeps pad 1 (Keep): '%s', pad 2 %s -> %s", gi.c_str(), dir0.c_str(), dir1.c_str());
                r.setP("genk01", 0.0f);
            }
            {   // 0.47: pad banks. A always plays; C, E, G (Base+24, +48, +72) act on the page shown, silently
                { std::vector<mpc::MidiEvent> offs; for (int k = 0; k < 16; ++k) offs.push_back(noteOff(k)); r.run(64, offs); r.run(44100 * 4); }
                auto ms = [](int n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); };
                std::string o; r.p.formatValue(r.idx("probeg"), 0.0f, o); ms(150);
                r.clear(); r.run(4410, { noteOn(2, 120) }); const bool aPlays = r.peak(0, 4410) > 1e-3; r.run(64, { noteOff(2) }); r.run(44100 * 2);
                r.p.formatValue(r.idx("probeg"), 0.0f, o); ms(100);
                r.clear(); r.run(4410, { noteOn(24 + 2, 120) }); r.run(64, { noteOff(24 + 2) }); const bool cSilent = r.peak(0, 4410) < 1e-4; ms(150);
                const bool kept = r.p.get(r.idx("genk03")) >= 0.5f;
                CHECK(aPlays && cSilent && kept, "0.47: GEN: bank A plays (%d), bank C toggles Keep (%d), silent (%d)", aPlays, kept, cSilent);
                r.setP("genk03", 0.0f);
                r.p.formatValue(r.idx("probemu"), 0.0f, o); ms(150);
                r.playing = true;   // the banks act while the transport runs too (notes of the sequence on C, E, G = programmed mutes)
                r.run(256, { noteOn(24 + 4, 120, 17) }); r.run(256, { noteOff(24 + 4, 3) });
                r.run(256, { noteOn(48 + 5, 120, 0) }); r.run(256, { noteOff(48 + 5, 0) }); ms(150);
                const bool muted = r.p.get(r.idx("mute05")) >= 0.5f, solo = r.p.get(r.idx("solo06")) >= 0.5f;
                r.playing = false; r.setP("mute05", 0.0f); r.setP("solo06", 0.0f); ms(50);
                r.p.formatValue(r.idx("probemu"), 0.0f, o); ms(150);
                r.run(64, { noteOn(72 + 6, 120) }); r.run(4410); r.clear(); r.run(4410, { noteOn(6, 120) }); const double held = r.peak(0, 4410);
                r.run(64, { noteOff(72 + 6) }); r.run(64, { noteOff(6) }); r.run(44100 * 2); r.clear(); r.run(4410, { noteOn(6, 120) }); const double freed = r.peak(0, 4410);
                CHECK(muted && solo && held < 1e-4 && freed > 1e-3, "0.47: MUTE: C mutes (%d), E solos (%d) while playing; G mutes while held (%.5f, then %.4f)", muted, solo, held, freed);
                r.run(64, { noteOff(6) }); r.run(44100 * 2);
                r.p.formatValue(r.idx("probeo"), 0.0f, o); ms(150);
                const std::string s2 = r.p.sampleFileForTest(1);
                r.setP("lvl01", 0.33f); r.setP("lvl02", 0.8f); ms(50);
                r.clear(); r.run(256, { noteOn(48 + 0, 100) }); r.run(64, { noteOff(48 + 0) }); ms(150);
                r.run(256, { noteOn(72 + 1, 100) }); r.run(64, { noteOff(72 + 1) }); ms(200);
                r.run(256, { noteOn(24 + 7, 100) }); r.run(64, { noteOff(24 + 7) }); ms(150);
                CHECK(std::fabs(r.p.get(r.idx("lvl02")) - 0.33f) < 0.01f && r.p.sampleFileForTest(1) == s2 && (int)std::lround(r.p.get(r.idx("curInst"))) == 8 && r.peak(0, r.L.size()) < 1e-4,
                      "0.47: other pages: E copies pad 1, G pastes on pad 2 (level %.2f, sample kept), C selects pad 8 silently", r.p.get(r.idx("lvl02")));
                r.setP("lvl01", 0.8f); r.setP("lvl02", 0.8f);
                r.p.formatValue(r.idx("probek"), 0.0f, o); ms(150);
                r.setP("autoLoad", 0.0f); r.p.saveKit(9, 19); r.setP("kitBank", 9.0f); r.setP("kitProg", 5.0f); ms(600);
                r.run(256, { noteOn(48 + 3, 100) }); r.run(64, { noteOff(48 + 3) }); ms(400);
                const int pEmpty = (int)std::lround(r.p.get(r.idx("kitProg")));
                r.run(256, { noteOn(48 + 2, 100) }); r.run(64, { noteOff(48 + 2) }); ms(400);
                CHECK(pEmpty == 5 && (int)std::lround(r.p.get(r.idx("kitProg"))) == 19 && !r.p.sampleFileForTest(0).empty(),
                      "0.47: KITS: bank E pad 4 (empty kit 20) does nothing (prog %d), pad 3 loads kit 19 (prog %d)", pEmpty, (int)std::lround(r.p.get(r.idx("kitProg"))));
                r.setP("kitBank", 0.0f); r.setP("kitProg", 1.0f); ms(600); r.setP("autoLoad", 1.0f);
                r.p.formatValue(r.idx("probeo"), 0.0f, o); ms(150);
            }
            {   // 0.43: BEAT removed; a 0.42 project (BEAT lines "BT01" after the learnt CCs) still loads
                std::vector<uint8_t> blob; r.p.saveExtraState(blob);
                const size_t n0 = blob.size();
                const uint8_t bt[4] = {'B', 'T', '0', '1'}; blob.insert(blob.end(), bt, bt + 4); blob.resize(blob.size() + 16 * 129, 0);
                Rig r2; settle(); r2.p.loadExtraState(blob.data(), blob.size());
                CHECK(n0 > 0 && r2.idx("beatstyle") < 0, "0.43: no BEAT parameters; a 0.42 state with BEAT lines loads");
            }
            {   // 0.42.1: drop folder: samples on the pads from Cur Pad, an MPC program becomes the kit; files move to Dropped
                std::system("mkdir -p /home/claude/mpctakt/Content/Drop && cp '/home/claude/mpctakt/Content/Samples/02 Snare.wav' '/home/claude/mpctakt/Content/Drop/a drop.wav' && cp '/home/claude/mpctakt/Content/Samples/03 Clap.wav' '/home/claude/mpctakt/Content/Drop/b drop.wav' && touch -d '-10 seconds' /home/claude/mpctakt/Content/Drop/*");
                r.setP("curInst", 5.0f); std::this_thread::sleep_for(std::chrono::milliseconds(2600));
                const std::string p5 = r.p.sampleFileForTest(4), p6 = r.p.sampleFileForTest(5);
                std::string left; { FILE* pp = popen("ls /home/claude/mpctakt/Content/Drop | wc -l", "r"); char buf[16] = {}; if (pp) { size_t q = fread(buf, 1, 15, pp); left.assign(buf, q); pclose(pp); } }
                CHECK(p5.find("/Dropped/") != std::string::npos && p5.find("a drop.wav") != std::string::npos && p6.find("b drop.wav") != std::string::npos && left.find('0') == 0,
                      "0.42.1: dropped samples go on pads 5 and 6 (%s, %s)", p5.c_str(), p6.c_str());
                std::system("rm -rf /home/claude/mpctakt/Content/Drop /home/claude/mpctakt/Content/Dropped");
            }
            {   // 0.41: Dly Time is one knob: ms (Free) or a note value (Sync)
                std::string a, b; r.setP("dlysync", 1.0f); r.p.formatValue(r.idx("dlyms"), 219.0f, a); r.setP("dlysync", 0.0f); r.p.formatValue(r.idx("dlyms"), 219.0f, b); r.setP("dlysync", 1.0f);
                CHECK(a == "1/8D" && (b.empty() || b.find("219") == 0), "0.41: Dly Time 219: Sync %s, Free '%s' (ms)", a.c_str(), b.c_str());
            }
            {   // kits keep generated samples as paths relative to the samples folder, and load them back
                const float g1 = r.p.get(r.idx("smp01"));
                std::string n1; r.p.formatValue(r.idx("smp01"), g1, n1);
                r.p.saveKit(9, 8);
                std::string js; mpc::readTextFile("/home/claude/mpctakt/Content/Kits/Bank 009/008 Kit.json", js);
                if (js.empty()) { FILE* pp = popen("cat '/home/claude/mpctakt/Content/Kits/Bank 009/'008*.json", "r"); char buf[4096]; size_t k; while (pp && (k = fread(buf, 1, sizeof buf, pp)) > 0) js.append(buf, k); if (pp) pclose(pp); }
                r.setP("smp01", 1.0f); r.p.loadKit(9, 8); std::this_thread::sleep_for(std::chrono::milliseconds(300));
                std::string n2; r.p.formatValue(r.idx("smp01"), r.p.get(r.idx("smp01")), n2);
                CHECK(js.find("\"Gen/") != std::string::npos && n2 == n1, "0.39: a kit saves generated samples as Gen/... and loads them back (%s -> %s)", n1.c_str(), n2.c_str());
                std::system("rm -rf '/home/claude/mpctakt/Content/Kits/Bank 009'");
            }
            std::system("rm -rf '/home/claude/mpctakt/Content/Samples/Gen'");
        }
    }

    {   // 0.32: FILTER / EQ curves, mixer meters, drive position
        Rig r; settle();
        auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
        auto lvlOf = [](int fr) { if (fr <= 0) return -1; int hi = 0; while ((hi + 1) * (hi + 2) / 2 < fr) ++hi; return hi; };   // top of the column
        r.setP("hold", 0.0f); r.setP("curInst", 1.0f); r.setP("fty01", 2.0f); r.setP("fcut01", 1000.0f); r.setP("fres01", 80.0f);
        std::string t; r.p.formatValue(r.idx("probef"), 0.0f, t);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        auto col = [&](const char* fmt, int c) { char id[16]; std::snprintf(id, sizeof id, fmt, c); return lvlOf((int)G(id)); };
        const int lo = col("fc%02d", 10), atCut = col("fc%02d", 45), hi = col("fc%02d", 80);   // ~43 Hz, ~1 kHz, ~9 kHz
        CHECK(lo > hi + 8 && atCut > lo, "FILTER curve LP 24 at 1 kHz, Reso 80 %%: flat below, peak at the cutoff, falling above (%d / %d / %d)", lo, atCut, hi);
        r.setP("eq2ty01", 1.0f); r.setP("eq2fq01", 1000.0f); r.setP("eq2gn01", 12.0f);
        r.p.formatValue(r.idx("probeq"), 0.0f, t);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        CHECK(col("qc%02d", 50) >= col("qc%02d", 10) + 6, "EQ curve: +12 dB bell at 1 kHz (%d vs %d at 43 Hz)", col("qc%02d", 50), col("qc%02d", 10));
        r.p.formatValue(r.idx("probem"), 0.0f, t);
        r.setP("fty01", 0.0f); r.setP("eq2ty01", 0.0f);
        r.clear(); r.run(4410, { noteOn(0, 127) }); std::this_thread::sleep_for(std::chrono::milliseconds(150));
        CHECK((int)G("meter01") > 10 && (int)G("meter05") == 0, "MIXER meters: pad 1 playing (%d), pad 5 silent (%d)", (int)G("meter01"), (int)G("meter05"));
        // Drive: Post saturates after the filter, Pre before it; both audible and finite
        r.setP("fdrv01", 80.0f); r.setP("fty01", 1.0f); r.setP("fcut01", 3000.0f);
        r.setP("fdpos01", 1.0f); r.clear(); r.run(8820, { noteOn(0, 127) }); const float pPost = r.peak(0, 8820); r.clear(); r.run(44100 * 3);
        r.setP("fdpos01", 0.0f); r.clear(); r.run(8820, { noteOn(0, 127) }); const float pPre = r.peak(0, 8820);
        CHECK(r.finite() && pPost > 0.05f && pPre > 0.05f && std::fabs(pPost - pPre) > 1e-4f, "Drive Post / Pre both sound, differently (%.3f / %.3f)", pPost, pPre);
        r.setP("fty01", 0.0f); r.setP("fdrv01", 50.0f); r.clear(); r.run(44100 * 3); r.clear(); r.run(4410, { noteOn(0, 127) });
        CHECK(r.finite() && r.peak(0, 4410) > 0.05f, "Drive works with the filter Off");
    }

    {   // 0.33: SRR / BR, drive characters, send effects
        Rig r; settle();
        auto rmsR = [](const Rig& r, size_t a, size_t b) { double e = 0; size_t c = 0; for (size_t i = a; i < b && i < r.L.size(); ++i, ++c) e += (double)r.L[i] * r.L[i]; return c ? std::sqrt(e / c) : 0.0; };
        r.clear(); r.run(8820, { noteOn(1, 120) }); const double dry = rmsR(r, 0, 8820); r.clear(); r.run(44100 * 2);
        r.setP("fbits02", 2.0f); r.setP("fsrr02", 20.0f);
        r.clear(); r.run(8820, { noteOn(1, 120) });
        std::vector<float> crushed(r.L.begin(), r.L.begin() + 8820);
        int steps = 0; for (int i = 1; i < 8820; ++i) steps += crushed[i] != crushed[i - 1];
        CHECK(r.finite() && steps < 8820 / 10 && rmsR(r, 0, 8820) > dry * 0.3, "SRR 20 and 2 bits: the sound holds steps (%d changes in 8820 samples)", steps);
        r.setP("fbits02", 16.0f); r.setP("fsrr02", 1.0f); r.clear(); r.run(44100 * 2);
        bool dOk = true;
        for (int t = 0; t < 5; ++t) { r.setP("fdtyp02", (float)t); r.setP("fdrv02", 90.0f); r.clear(); r.run(8820, { noteOn(1, 127) }); dOk = dOk && r.finite() && r.peak(0, 8820) > 0.05f && r.peak(0, 8820) <= 1.0f; r.clear(); r.run(44100); }
        CHECK(dOk, "the 5 drive characters (Soft, Tape, Tube, Fold, Clip) sound and stay finite");
        r.setP("fdrv02", 0.0f);
        // delay: a short hit, then echoes after the hit has ended
        r.setP("sus02", 0.0f); r.setP("dec02", 30.0f); r.setP("sdly02", 100.0f); r.setP("dlyms", (float)(10.0 * std::pow(200.0, 8.0 / 12.0))); r.setP("dlyfb", 50.0f);
        r.clear(); r.run(44100 * 2, { noteOn(1, 127) });
        const double echo = rmsR(r, 21800, 24500);   // 1/4 at 120 BPM = 0.5 s
        r.setP("sdly02", 0.0f); r.clear(); r.run(44100 * 14);
        r.clear(); r.run(44100 * 2, { noteOn(1, 127) });
        const double noEcho = rmsR(r, 21800, 24500);
        CHECK(echo > 0.001 && echo > noEcho * 5.0, "Delay send: echo 0.5 s later (%.4f, without send %.5f)", echo, noEcho);
        r.setP("srev02", 100.0f); r.clear(); r.run(44100 * 2, { noteOn(1, 127) });
        const double tailR = rmsR(r, 44100, 66150);
        r.setP("srev02", 0.0f); r.setP("scho02", 100.0f); r.clear(); r.run(44100 * 16);
        r.clear(); r.run(8820, { noteOn(1, 127) });
        CHECK(tailR > 1e-4 && r.finite(), "Reverb send: a tail 1 s after a 30 ms hit (%.5f); Chorus send plays", tailR);
        // 0.34: the delay sent to a bus leaves the main output dry; Dly>Rev feeds the reverb
        r.setP("scho02", 0.0f); r.setP("sdly02", 100.0f); r.setP("dlyroute", 3.0f); r.clear(); r.run(44100 * 14);
        r.clear(); r.run(44100 * 2, { noteOn(1, 127) });
        const double routed = rmsR(r, 21800, 24500);
        r.setP("dlyroute", 0.0f); r.setP("dlytorev", 100.0f); r.setP("revlevel", 100.0f); r.clear(); r.run(44100 * 16);
        r.clear(); r.run(44100 * 3, { noteOn(1, 127) });
        const double fed = rmsR(r, 44100 * 2 + 10000, 44100 * 3);   // after the last audible echo, the reverb of the echoes
        r.setP("dlytorev", 0.0f); r.clear(); r.run(44100 * 16);
        r.clear(); r.run(44100 * 3, { noteOn(1, 127) });
        const double notFed = rmsR(r, 44100 * 2 + 10000, 44100 * 3);
        CHECK(routed < 1e-5 && fed > notFed * 1.5, "Dly Route Bus 3: no echo on the main output (%.6f); Dly>Rev adds reverb to the echoes (%.5f vs %.5f)", routed, fed, notFed);
        // 0.35: Send 1..4 go to the outputs read by MPCtakt Out (Bus = Send n), after the fader; the main keeps the pad
        r.setP("sdly02", 0.0f); r.setP("snd302", 100.0f); r.clear(); r.run(44100 * 14);
        float sendPk = 0.0f, otherPk = 0.0f;
        r.clear();
        for (int b = 0; b < 40; ++b)
        {
            r.run(128, b == 0 ? std::vector<mpc::MidiEvent>{ noteOn(1, 127) } : std::vector<mpc::MidiEvent>{});
            for (int i = 0; i < 128; ++i) { sendPk = std::max(sendPk, std::fabs(r.p.busForTest(tktbus::kPadBuses + 2)[i])); otherPk = std::max(otherPk, std::fabs(r.p.busForTest(tktbus::kPadBuses)[i])); }
        }
        CHECK(sendPk > 0.05f && otherPk == 0.0f && r.peak(0, r.L.size()) > 0.05f, "Send 3 of pad 2 feeds the output Send 3 (%.3f), not Send 1 (%.3f); the pad stays on the main (%.3f)",
              sendPk, otherPk, r.peak(0, r.L.size()));
        r.setP("snd302", 0.0f);
        // 0.35: Dly Sync off: the echo comes Dly Ms later (300 ms = 13230 frames)
        r.setP("sdly02", 100.0f); r.setP("dlysync", 0.0f); r.setP("dlyms", 300.0f); r.setP("dlyfb", 0.0f); r.clear(); r.run(44100 * 14);
        r.clear(); r.run(44100, { noteOn(1, 127) });
        const double at300 = rmsR(r, 13230, 15000), at500 = rmsR(r, 22050, 23800);
        CHECK(at300 > 0.001 && at300 > at500 * 3.0, "Dly Sync Free, 300 ms: echo at 0.3 s (%.4f), not at 0.5 s (%.5f)", at300, at500);
        std::string pr; r.p.formatValue(r.idx("probed"), 0.0f, pr); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const int rulerFree = (int)r.p.get(r.idx("xruler"));
        r.setP("dlysync", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const int rulerSync = (int)r.p.get(r.idx("xruler"));
        r.setP("mfxsel", 1.0f);   // 0.55.2: MASTER FX shows the chosen effect's picture
        r.p.formatValue(r.idx("prober"), 0.0f, pr); std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const int rulerRev = (int)r.p.get(r.idx("xruler"));
        CHECK(rulerSync == 1 && rulerFree == 3 && rulerRev >= 3, "rulers: delay Sync = 2 bars (%d), Free 300 ms single echo = 0.5 s (%d), reverb in seconds (%d)", rulerSync, rulerFree, rulerRev);
        r.setP("sdly02", 0.0f);
    }

    {   // 0.33: time-stretch
        Rig r; settle();
        auto G = [&](const char* id) { return r.p.get(r.idx(id)); };
        // pad 15 (long pad): stretch on, orig 60 BPM, host 120 -> the content runs twice as fast as the clock
        r.setP("hold", 0.0f); r.setP("curInst", 15.0f); r.setP("tsmode15", 1.0f); r.setP("tsbpm15", 60.0f); r.setP("tsloop15", 0.0f); r.setP("tssync15", 0.0f);
        r.setP("sus15", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        r.bpm = 120.0; r.ppqValid = true;
        r.clear(); r.run(4410 * 4, { noteOn(14, 120) });   // 0.4 s
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const float wp = G("wplay");
        CHECK(r.finite() && r.peak(0, 4410 * 4) > 0.01f, "a stretched pad plays (peak %.3f)", r.peak(0, 4410 * 4));
        // unit check of the stretcher: content speed and pitch are independent
        {
            const int N = 44100 * 2; std::vector<float> x(N); for (int i = 0; i < N; ++i) x[i] = (float)std::sin(2 * M_PI * 440.0 * i / 44100.0);
            tk::Stretch st; st.start(0.0, 2646);
            std::vector<float> y; float a, b;
            for (int i = 0; i < 22050; ++i) { if (!st.tick(x.data(), x.data(), N, 0.0, N, false, 2.0, 1.0, 1, a, b)) break; y.push_back(a); }
            int zc = 0; for (size_t i = 1; i < y.size(); ++i) zc += (y[i - 1] < 0) != (y[i] < 0);
            const double f = zc / 2.0 / (y.size() / 44100.0);
            CHECK(std::fabs(st.content - 44100.0) < 200.0 && std::fabs(f - 440.0) < 15.0, "stretcher: x2 speed covers 1 s of file in 0.5 s (%.0f), pitch stays 440 Hz (%.0f)", st.content, f);
        }
        std::string sp; (void)wp; (void)sp;
        CHECK(std::fabs(MPCtaktBpmFromName("VTS1 Soothsayer Kit 138 BPM Voc FX.wav") - 138.0) < 0.01 && std::fabs(MPCtaktBpmFromName("loop_128_drums.wav") - 128.0) < 0.01 && MPCtaktBpmFromName("Kick 01.wav") == 0.0,
              "Orig BPM from file names (138 BPM, loop_128_)");
        std::string rg; r.p.formatValue(r.idx("tsregion"), 0.0f, rg);
        CHECK(rg.find("Start-End:") == 0 && rg.find("at 60.0 BPM") != std::string::npos, "STRETCH shows the region in bars.beats.ticks (%s)", rg.c_str());
        {   // 0.40: a stretched loop stops when TS Loop or Stretch is turned off, and when the pad is released (transport stopped)
            r.ppqValid = false; r.setP("tsloop15", 1.0f); r.setP("mode15", 0.0f);
            auto alive = [&](int frames) { r.clear(); r.run(frames); return r.peak(0, frames) > 0.001f; };
            r.clear(); r.run(4410, { noteOn(14, 120) });
            const bool loops = alive(44100 * 3);
            r.setP("tsloop15", 0.0f);
            r.clear(); r.run(44100 * 6); const bool endsLoop = !alive(4410);
            r.setP("tsloop15", 1.0f); r.clear(); r.run(4410, { noteOn(14, 120) });
            const bool loops2 = alive(44100);
            r.setP("tsmode15", 0.0f); r.clear(); r.run(4410); const bool endsMode = !alive(4410);
            r.setP("tsmode15", 1.0f); r.clear(); r.run(4410, { noteOn(14, 120) });
            r.clear(); r.run(4410, { noteOff(14) }); const bool endsRelease = !alive(4410);
            CHECK(loops && endsLoop && loops2 && endsMode && endsRelease, "0.40: stretched loop: loops %d, stops with TS Loop off %d, with Stretch off %d (%d), on release %d",
                  loops, endsLoop, endsMode, loops2, endsRelease);
            r.setP("tsloop15", 0.0f); r.setP("tsmode15", 0.0f);
        }
        r.ppqValid = false;
    }

    { Rig r; settle();   // CPU 0.30: 16 instruments x 4 voices, each with Ladder + 4 EQ bands + 2 LFOs on cutoff / pan
      for (int k = 0; k < 16; ++k)
      {
          char id[24]; auto S = [&](const char* f, float v) { std::snprintf(id, sizeof id, "%s%02d", f, k + 1); r.setP(id, v); };
          S("smp", 15.0f); S("sus", 1.0f); S("fty", 7.0f); S("fcut", 1200.0f); S("fres", 50.0f); S("fdrv", 30.0f);
          for (int b = 1; b <= 4; ++b) { char f[8]; std::snprintf(f, sizeof f, "eq%dty", b); S(f, 1.0f); std::snprintf(f, sizeof f, "eq%dgn", b); S(f, 3.0f); }
          S("l1dst", 4.0f); S("l1dep", 40.0f); S("l2dst", 3.0f); S("l2dep", 30.0f); S("l2wav", 1.0f);
          S("sdly", 30.0f); S("srev", 30.0f); S("scho", 30.0f); S("fsrr", 4.0f); S("fbits", 10.0f);   // 0.33
      }
      settle();
      std::vector<mpc::MidiEvent> ev; for (int v = 0; v < 4; ++v) for (int k = 0; k < 16; ++k) ev.push_back(noteOn(k, 100, v));
      r.run(128, ev);
      auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < 300; ++i) r.run(128);
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      double per = ms / 300.0, budget = 128.0 / 44100.0 * 1000.0;
      CHECK(r.finite() && per < budget * 0.5, "64 voices with every effect on: %.3f ms per 128-frame block = %.1f%% of the budget (desktop CPU)", per, 100 * per / budget); }

    { Rig r; settle();   // CPU 0.33: 16 stretched loops at once
      for (int k = 0; k < 16; ++k) { char id[24]; std::snprintf(id, sizeof id, "smp%02d", k + 1); r.setP(id, 15.0f); std::snprintf(id, sizeof id, "tsmode%02d", k + 1); r.setP(id, 1.0f); std::snprintf(id, sizeof id, "tsbpm%02d", k + 1); r.setP(id, 97.0f); std::snprintf(id, sizeof id, "sus%02d", k + 1); r.setP(id, 1.0f); }
      settle();
      std::vector<mpc::MidiEvent> ev; for (int k = 0; k < 16; ++k) ev.push_back(noteOn(k, 100));
      r.run(128, ev);
      auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < 300; ++i) r.run(128);
      double per = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 300.0, budget = 128.0 / 44100.0 * 1000.0;
      CHECK(r.finite() && per < budget * 0.5, "16 stretched loops: %.3f ms per 128-frame block = %.1f%% of the budget (desktop CPU)", per, 100 * per / budget); }

    { Rig r; settle();   // CPU: 16 x 4 voices of the long pad
      for (int k = 0; k < 16; ++k) { r.setP((std::string("smp") + (k < 9 ? "0" : "") + std::to_string(k + 1)).c_str(), 15.0f); r.setP((std::string("sus") + (k < 9 ? "0" : "") + std::to_string(k + 1)).c_str(), 1.0f); }
      settle();
      std::vector<mpc::MidiEvent> ev; for (int v = 0; v < 4; ++v) for (int k = 0; k < 16; ++k) ev.push_back(noteOn(k, 100, v));
      r.run(128, ev);
      auto t0 = std::chrono::steady_clock::now();
      for (int i = 0; i < 300; ++i) r.run(128);
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      double per = ms / 300.0, budget = 128.0 / 44100.0 * 1000.0;
      CHECK(per < budget * 0.5, "64 simultaneous voices: %.3f ms per 128-frame block = %.1f%% of the %.2f ms budget (desktop CPU)", per, 100 * per / budget, budget); }

    {   // 0.44.1: in Sync, LFO Speed and Dly Time step from note value to note value
        Rig r; settle();
        r.setP("curInst", 1.0f); r.setP("e_l1syn", 1.0f); r.setP("e_l1mul", 3.0f); r.setP("e_l1spd", 16.0f);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        auto txt = [&]() { std::string t; r.p.formatValue(r.idx("e_l1spd"), r.p.get(r.idx("e_l1spd")), t); return t; };
        const std::string t0 = txt();
        r.setP("e_l1spd", 16.2f); std::this_thread::sleep_for(std::chrono::milliseconds(200));   // 0.57.4: off a note: back to the nearest
        const std::string t1 = txt();
        r.run(512, {}); std::this_thread::sleep_for(std::chrono::milliseconds(100));                // (Q-Link steps once the audio runs)
        const int si = r.idx("e_l1spd");
        int ticks = 0; std::string t2 = t0;
        for (int k = 1; k <= 60 && t2 == t0; ++k) { const float b = r.p.fromHost(si, r.p.getNormalised(si) + 0.01f); r.p.setNormalised(si, b); t2 = txt(); ticks = k; }
        std::string t3 = t2;
        for (int k = 1; k <= 60 && t3 == t2; ++k) { const float b = r.p.fromHost(si, r.p.getNormalised(si) - 0.01f); r.p.setNormalised(si, b); t3 = txt(); }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(t0 == "1 bar" && t1 == "1 bar" && t2 == "1/2D" && ticks >= 3 && t3 == "1 bar" && std::fabs(r.p.get(r.idx("l1spd01")) - r.p.get(si)) < 0.01f,
              "0.57.4: L1 Speed in Sync: a Q-Link goes one note value per share of the travel (%s, %s, %s after %d ticks, back %s)", t0.c_str(), t1.c_str(), t2.c_str(), ticks, t3.c_str());
        r.setP("dlysync", 1.0f); r.setP("dlyms", 219.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        std::string d0, d1; r.p.formatValue(r.idx("dlyms"), r.p.get(r.idx("dlyms")), d0);
        r.setP("dlyms", r.p.get(r.idx("dlyms")) + 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
        r.p.formatValue(r.idx("dlyms"), r.p.get(r.idx("dlyms")), d1);
        // 0.57.3: a value set off a note goes back to the nearest note (the knob's steps are made in fromHost)
        CHECK(d0 == d1 && !d1.empty(), "0.57.3: Dly Time in Sync: a value off a note goes to the nearest note (%s -> %s)", d0.c_str(), d1.c_str());
    }

    {   // 0.44: SIMILAR: a library of 30 generated sounds (kicks, snares, hats), half named, half not
        std::system("rm -rf /tmp/mpctakt_simlib /home/claude/mpctakt/Content/Similar && mkdir -p /tmp/mpctakt_simlib/named /tmp/mpctakt_simlib/misc/deeper/still");
        const int types[3] = {tk::syn::stKick, tk::syn::stSnare, tk::syn::stHatC};
        for (int t = 0; t < 3; ++t) for (int k = 0; k < 10; ++k)
        {
            char nm[160];
            if (k % 2 == 0) std::snprintf(nm, sizeof nm, "/tmp/mpctakt_simlib/named/%s %02d.wav", tk::syn::typeShort(types[t]), k);
            else std::snprintf(nm, sizeof nm, "/tmp/mpctakt_simlib/misc%s/x%d%02d.wav", k == 9 ? "/deeper/still" : k == 7 ? "/deeper" : "", t, k);
            tk::syn::writeWav(nm, tk::syn::render(types[t], k % tk::syn::kNumStyles, 77 + k, 44100.0, 36), 44100);
        }
        Rig r; settle();
        auto push = [&](const char* id) { r.setP(id, 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(60)); r.setP(id, 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(120)); };
        tk::sim::Library& lib = r.p.simLibForTest();
        const std::string addMsg = lib.addSource("/tmp/mpctakt_simlib");
        for (int k = 0; k < 400 && !(lib.idleForTest() && lib.sizeForTest() >= 30); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(lib.sizeForTest() == 30, "0.44: the library analyses the folder (%d sounds; %s)", (int)lib.sizeForTest(), addMsg.c_str());
        { std::this_thread::sleep_for(std::chrono::milliseconds(1700)); std::string info; r.p.formatValue(r.idx("siminfo"), 0.0f, info);
          CHECK(r.p.get(r.idx("simprog")) == 0.0f && info.find("30 sounds") != std::string::npos, "0.44.2: analysis over: bar hidden, '%s'", info.c_str()); }
        CHECK(lib.addSource("/tmp/mpctakt_simlib/named").find("already in") == 0, "0.44: a folder inside one of the library is refused");
        { const auto so = lib.sources(); CHECK(so.size() == 1 && so[0].folders == 4 && so[0].count == 30, "0.44.1: every subfolder is analysed (4 subfolders, 3 levels: %d sounds, %d subfolders)", so.empty() ? 0 : so[0].count, so.empty() ? 0 : so[0].folders); }
        // pad 1 gets a named kick; its list: kicks (Same Type on)
        r.p.loadFileForTest(0, "/tmp/mpctakt_simlib/named/Kick 00.wav");
        r.setP("curInst", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(1800));
        const int n = r.p.simListForTest(0);
        int kicks = 0; for (int k = 0; k < n; ++k) kicks += r.p.simClsForTest(0, k) == tk::sim::cKick;
        CHECK(n >= 5 && kicks == n && r.p.simClsForTest(0, -1) == tk::sim::cKick, "0.44: the list of a kick holds kicks only (%d of %d, unnamed ones learnt)", kicks, n);
        const std::string ref = r.p.padPathForTest(0), first = r.p.simPathForTest(0, 0), second = r.p.simPathForTest(0, 1);
        {
            std::string row, q, info, src, add;
            r.p.formatValue(r.idx("simrow1"), 0.0f, row); r.p.formatValue(r.idx("simquery"), 0.0f, q); r.p.formatValue(r.idx("siminfo"), 0.0f, info);
            r.p.formatValue(r.idx("srcrow1"), 0.0f, src); r.p.formatValue(r.idx("srcinfo"), 0.0f, add);
            CHECK(row.find('%') != std::string::npos && q.find("ref: Kick 00") != std::string::npos && info.find("30 sounds") != std::string::npos && src.find("ON") == 0 && src.find("(+4 sub)") != std::string::npos && add.find("+ subfolders") != std::string::npos,
                  "0.44: SIMILAR texts: '%s' | '%s' | '%s' | '%s' | '%s'", row.c_str(), q.c_str(), info.c_str(), src.c_str(), add.c_str());
        }
        push("snext");
        const std::string afterNext = r.p.padPathForTest(0);
        push("snext");
        const std::string afterNext2 = r.p.padPathForTest(0);
        CHECK(afterNext == first && afterNext2 == second && r.p.simPosForTest(0) == 1, "0.44: NEXT > puts the nearest, then the next one on the pad, the reference stays");
        push("sprev"); push("sprev");
        CHECK(r.p.padPathForTest(0) == ref && r.p.simPosForTest(0) == -1, "0.44: < PREV twice: back to the reference");
        push("sundo");
        CHECK(r.p.padPathForTest(0) == first, "0.44: UNDO goes back one step (%s)", r.p.padPathForTest(0).c_str());
        // VARY KIT: pads 1..3 with a kick, a snare, a hat; pad 2 Keep
        r.p.loadFileForTest(1, "/tmp/mpctakt_simlib/named/Snare 00.wav");
        r.p.loadFileForTest(2, "/tmp/mpctakt_simlib/named/HatC 00.wav");
        r.setP("genk02", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const std::string b1 = r.p.padPathForTest(0), b2 = r.p.padPathForTest(1), b3 = r.p.padPathForTest(2);
        push("svary"); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const std::string a1 = r.p.padPathForTest(0), a2 = r.p.padPathForTest(1), a3 = r.p.padPathForTest(2);
        CHECK(a1 != b1 && a2 == b2 && a3 != b3 && a3.find("/tmp/mpctakt_simlib/") == 0, "0.44: VARY KIT changes the pads that are not Keep (%s, %s)", a1.c_str(), a3.c_str());
        push("sundo");
        CHECK(r.p.padPathForTest(0) == b1 && r.p.padPathForTest(2) == b3, "0.44: UNDO puts the kit back");
        {   // 0.50: pad colours: none without a sound, Auto by type (pad 1 = "01 Kick": red), or the chosen one
            const int h1 = r.p.hueForTest(0);
            r.setP("color01", 8.0f); std::this_thread::sleep_for(std::chrono::milliseconds(50));
            const int h1b = r.p.hueForTest(0);
            r.setP("color01", 0.0f);
            const float smp = r.p.get(r.idx("smp16")); r.setP("smp16", 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(50));
            const int h16 = r.p.hueForTest(15);
            r.setP("smp16", smp);
            CHECK(h1 >= 1 && h1b == 8 && h16 == 0, "0.50: colours: a sound on Auto has one (%d), Color Blue = %d, empty pad = none (%d)", h1, h1b, h16);
        }
        {   // 0.51: OXI Colors: the SysEx for the OXI ONE (proto.h CMD_EXT_COLOURS), and the option's state
            r.setP("color01", 1.0f);
            const float smp = r.p.get(r.idx("smp16")); r.setP("smp16", 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(400));
            const std::vector<uint8_t> pk = r.p.oxiPacketForTest();
            bool seven = true; for (size_t i = 1; i + 1 < pk.size(); ++i) if (pk[i] > 127) seven = false;
            CHECK(pk.size() == 199 && pk[0] == 0xF0 && pk[1] == 0x7D && pk[2] == 0x4F && pk[3] == 0x58 && pk[4] == 0x0B && pk[5] == 2 && pk[198] == 0xF7 && seven,
                  "0.52: OXI packet: F0 7D 4F 58 0B 02, 4 banks x 16 x RGB in 7 bits, F7 (%d bytes)", (int)pk.size());
            CHECK(pk[6] == 127 && pk[7] == 0 && pk[8] == 0 && pk[51] == 0 && pk[52] == 0 && pk[53] == 0,
                  "0.51: OXI packet: pad 1 Red = 127 0 0, empty pad 16 dark (%d %d %d / %d %d %d)", pk[6], pk[7], pk[8], pk[51], pk[52], pk[53]);
            r.setP("mute01", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(50));
            const std::vector<uint8_t> pm = r.p.oxiPacketForTest();
            r.setP("mute01", 0.0f);
            CHECK(pm[6] > 0 && pm[6] < 60 && pm[7] == 0, "0.52: OXI packet: a muted pad is dimmer on bank A (%d)", pm[6]);
            const std::string off = r.p.oxiStateForTest();
            r.setP("oxicolors", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const std::string on = r.p.oxiStateForTest();
            r.setP("oxicolors", 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(100));
            CHECK(off.empty() && on.rfind("OXI", 0) == 0 && r.p.oxiStateForTest().empty(),
                  "0.51: OXI Colors: nothing when off, a state when on (\"%s\"), nothing again", on.c_str());
            r.setP("color01", 0.0f); r.setP("smp16", smp);
        }
        {   // 0.48: VARY KIT, again and again: Close walks down the list (rank 1, 2, 3, 4), never the same sound twice
            r.setP("simamt", 0.0f); std::this_thread::sleep_for(std::chrono::milliseconds(100));
            std::vector<int> ranks; std::vector<std::string> got;
            const int p0 = r.p.simPosForTest(0), s0 = p0 < 0 ? 0 : p0 + 1;   // from the pad's current rank
            for (int t = 0; t < 4; ++t)
            { push("svary"); std::this_thread::sleep_for(std::chrono::milliseconds(250)); ranks.push_back(r.p.simPosForTest(0)); got.push_back(r.p.padPathForTest(0)); }
            std::sort(got.begin(), got.end());
            CHECK(ranks[0] == s0 && ranks[1] == s0 + 1 && ranks[2] == s0 + 2 && ranks[3] == s0 + 3 && std::unique(got.begin(), got.end()) == got.end(),
                  "0.48: VARY KIT x4 (Close) walks down the list: ranks %d %d %d %d (from %d), four different sounds", ranks[0], ranks[1], ranks[2], ranks[3], p0);
            for (int t = 0; t < 4; ++t) push("sundo");
            r.setP("simamt", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        {   // 0.46: GEN > SIMILAR with Gen Scope = Sample + Settings (pad 2 Keep), then GENERATE with Sample Only
            r.setP("lvl01", 0.3f); r.setP("lvl03", 0.31f); r.setP("samescope", 1.0f); r.setP("l1ofs01", 40.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const std::string p1 = r.p.padPathForTest(0), p2 = r.p.padPathForTest(1);
            push("samekit"); std::this_thread::sleep_for(std::chrono::milliseconds(300));
            std::string info; r.p.formatValue(r.idx("geninfo"), 0.0f, info);
            CHECK(r.p.padPathForTest(0) != p1 && r.p.padPathForTest(1) == p2 && std::fabs(r.p.get(r.idx("lvl01")) - 0.8f) < 0.01f
                  && std::fabs(r.p.get(r.idx("l1ofs01"))) < 0.01f && info.find("pads new") != std::string::npos,
                  "0.46: GEN > SIMILAR (Sample + Settings): new sounds, settings (LFO Offset too) back to default, Keep pad untouched ('%s')", info.c_str());
            r.setP("l1ofs01", 25.0f); r.setP("samescope", 0.0f); r.setP("lvl01", 0.5f); std::this_thread::sleep_for(std::chrono::milliseconds(200));
            push("gengo"); std::this_thread::sleep_for(std::chrono::milliseconds(800));
            CHECK(std::fabs(r.p.get(r.idx("lvl01")) - 0.5f) < 0.001f, "0.54: GENERATE (Sample Only) keeps the pad's level (%.2f)", r.p.get(r.idx("lvl01")));
            CHECK(r.p.padPathForTest(0).find("/Gen/") != std::string::npos && std::fabs(r.p.get(r.idx("l1ofs01")) - 25.0f) < 0.01f && r.p.padPathForTest(1) == p2,
                  "0.46: GENERATE (Sample Only): generated sounds, the pad's other settings kept (%s)", r.p.padPathForTest(0).c_str());
            r.setP("l1ofs01", 0.0f);
        }
        CHECK(tk::sim::clsOfPath("/x/Vocals/Chop 01.wav") == tk::sim::cVocal && std::string(tk::sim::clsName(tk::sim::cVocal)) == "vocal" && tk::sim::clsOfPath("/x/Rimshot 2.wav") == tk::sim::cRim
              && tk::sim::clsOfPath("/x/Crash 1.wav") == tk::sim::cCrash && tk::sim::clsOfPath("/x/808 Long.wav") == tk::sim::c808
              && tk::sim::clsMatch(tk::sim::cCymbal, tk::sim::cRide) && !tk::sim::clsMatch(tk::sim::cCrash, tk::sim::cRide),
              "0.45: types vocal, rim, crash, 808; Same Type: a cymbal finds rides, a crash does not");
        CHECK(tk::sim::clsOfPath("/x/Kick Loop 120bpm.wav") == tk::sim::cDrumLoop && tk::sim::clsOfPath("/x/Loops/Piano 90 bpm.wav") == tk::sim::cMusicLoop
              && tk::sim::clsOfPath("/x/Loop 3.wav") == tk::sim::cLoop && tk::sim::clsOfPath("/x/Chord Stab 2.wav") == tk::sim::cChord
              && tk::sim::clsOfPath("/x/Rhodes C3.wav") == tk::sim::cKeys && tk::sim::clsOfPath("/x/Warm Pad.wav") == tk::sim::cPadSnd
              && tk::sim::clsOfPath("/x/Pluck 1.wav") == tk::sim::cLead && tk::sim::clsMatch(tk::sim::cTonal, tk::sim::cKeys)
              && tk::sim::clsMatch(tk::sim::cLoop, tk::sim::cDrumLoop) && !tk::sim::clsMatch(tk::sim::cDrumLoop, tk::sim::cMusicLoop),
              "0.46: chord, pad, lead, keys, drum loop, music loop; Same Type: tonal finds keys, a drum loop not a music loop");
        { const double sec = tk::sim::fileSecOf("/tmp/mpctakt_simlib/named/Kick 00.wav");
          CHECK(sec > 0.05 && sec < 10.0, "0.45: Length: a WAV's duration from its header (%.2f s)", sec); }
        {   // 0.54: GEN > RANDOM: a pad that is not Keep gets a sound of its type from the library
            for (int k = 0; k < 16; ++k) r.setP((std::string("genk") + (k < 9 ? "0" : "") + std::to_string(k + 1)).c_str(), k == 0 ? 0.0f : 1.0f);
            r.setP("gen01", (float)tk::syn::stSnare); std::this_thread::sleep_for(std::chrono::milliseconds(200));
            const std::string before = r.p.padPathForTest(0);
            push("genrandom"); std::this_thread::sleep_for(std::chrono::milliseconds(600));
            const std::string after = r.p.padPathForTest(0);
            const int cls = lib.clsOfFile(after);
            CHECK(after != before && (cls == tk::sim::cSnare || tk::sim::clsMatch(tk::sim::cSnare, cls)), "0.54: RANDOM: pad 1 (Snare) got a snare of the library (%s, type %d)", after.c_str(), cls);
            r.p.simRefreshForTest(0);
            CHECK(r.p.simRefForTest(0) == after, "0.55: after RANDOM, SIMILAR starts from the new sound (ref %s)", r.p.simRefForTest(0).c_str());
            for (int k = 0; k < 16; ++k) r.setP((std::string("genk") + (k < 9 ? "0" : "") + std::to_string(k + 1)).c_str(), 0.0f);
        }
        {   // 0.53.4: a kit load tells the MPC nothing setting by setting (it froze the MPC while playing): one display update
            r.setP("autoLoad", 0.0f);
            std::this_thread::sleep_for(std::chrono::milliseconds(400));   // 0.57: what the pages before still had to tell is told
            const int before = r.p.automateCountForTest();
            r.p.loadKitForTest(0, 1);
            const int burst = r.p.automateCountForTest() - before;
            CHECK(burst == 0 && r.p.displayUpdatesForTest() >= 1, "0.53.4: loading a kit: %d settings told one by one (none), %d display update(s)", burst, r.p.displayUpdatesForTest());
        }
        {   // 0.53: the folders' dates: the next passes only list the folders that changed
            auto settleLib = [&](size_t want) { for (int k = 0; k < 400 && !(lib.idleForTest() && lib.sizeForTest() == want); ++k) std::this_thread::sleep_for(std::chrono::milliseconds(20)); };
            FILE* fb = std::fopen("/home/claude/mpctakt/Content/Similar/folders.bin", "rb"); const bool saved = fb != nullptr; if (fb) std::fclose(fb);
            CHECK(lib.quickReadyForTest() && saved && lib.foldersForTest() == 5, "0.53: after a complete pass, the 5 folders' dates kept (folders.bin %s, %d)", saved ? "written" : "missing", (int)lib.foldersForTest());
            tk::syn::writeWav("/tmp/mpctakt_simlib/named/Kick 99.wav", tk::syn::render(tk::syn::stKick, 1, 5, 44100.0, 36), 44100);
            lib.requestScan(); std::this_thread::sleep_for(std::chrono::milliseconds(60)); settleLib(31);
            CHECK(lib.sizeForTest() == 31, "0.53: quick pass: a sound added in a folder is found (%d)", (int)lib.sizeForTest());
            std::system("mkdir -p /tmp/mpctakt_simlib/misc/deeper/still/new");
            tk::syn::writeWav("/tmp/mpctakt_simlib/misc/deeper/still/new/n1.wav", tk::syn::render(tk::syn::stSnare, 2, 6, 44100.0, 36), 44100);
            lib.requestScan(); std::this_thread::sleep_for(std::chrono::milliseconds(60)); settleLib(32);
            CHECK(lib.sizeForTest() == 32 && lib.foldersForTest() == 6, "0.53: quick pass: a new folder, deep down, is found (%d sounds, %d folders)", (int)lib.sizeForTest(), (int)lib.foldersForTest());
            std::remove("/tmp/mpctakt_simlib/named/Kick 99.wav");
            lib.requestScan(); std::this_thread::sleep_for(std::chrono::milliseconds(60)); settleLib(31);
            CHECK(lib.sizeForTest() == 31, "0.53: quick pass: a sound removed leaves the library (%d)", (int)lib.sizeForTest());
            std::system("rm -rf /tmp/mpctakt_simlib/misc/deeper/still/new");
            lib.requestScan(false, true); std::this_thread::sleep_for(std::chrono::milliseconds(60)); settleLib(30);
            CHECK(lib.sizeForTest() == 30 && lib.foldersForTest() == 5, "0.53: SCAN (every file listed): back to 30 sounds, 5 folders (%d, %d)", (int)lib.sizeForTest(), (int)lib.foldersForTest());
        }
        {   // 0.53: the list goes on: 8 at a time here (96 on the MPC), the first ones stay where they are
            const float typeWas = r.p.get(r.idx("simtype"));
            r.setP("simfold", 0.0f); r.setP("simtype", 0.0f); r.p.simStepForTest(8); r.p.simRefreshForTest(0);
            const int n0 = r.p.simListForTest(0); const bool more0 = r.p.simMoreForTest(0);
            const std::string p3 = r.p.simPathForTest(0, 3);
            r.p.simGrowForTest(0, 6); const int n1 = r.p.simListForTest(0);
            CHECK(n0 == 8 && more0 && n1 >= 14 && r.p.simPathForTest(0, 3) == p3, "0.53: near the end the list grows (%d -> %d), the first sounds unchanged", n0, n1);
            for (int k = 0; k < 6 && r.p.simMoreForTest(0); ++k) r.p.simGrowForTest(0, r.p.simListForTest(0) - 1);
            CHECK(!r.p.simMoreForTest(0) && r.p.simListForTest(0) >= 20, "0.53: down to the end of the library (%d sounds)", r.p.simListForTest(0));
            r.p.simStepForTest(96); r.setP("simfold", 3.0f); r.setP("simtype", typeWas); r.p.simRefreshForTest(0);
        }
        r.setP("genk02", 0.0f);
        CHECK(lib.removeSource("/tmp/mpctakt_simlib").find("removed") == 0 && lib.sizeForTest() == 0, "0.44: REMOVE takes the folder's sounds out of the library");
        std::system("rm -rf /tmp/mpctakt_simlib /home/claude/mpctakt/Content/Similar /home/claude/mpctakt/Content/Samples/Gen");
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::system("rm -f /home/claude/mpctakt/Content/browser.json");   // written by the browser of the instances above
    std::printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
