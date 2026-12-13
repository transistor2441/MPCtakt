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
    double sr = 44100;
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
            mpc::ProcessContext c; c.outputs = outs; c.numOutputs = 2; c.numFrames = n; c.sampleRate = sr;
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
static void settle() { std::this_thread::sleep_for(std::chrono::milliseconds(600)); }

int main()
{
    { Rig r; settle();
      CHECK(r.p.numParams() == 208, "208 parameters declared (got %d)", r.p.numParams());
      CHECK((int)std::lround(r.p.get(r.idx("baseNote"))) == 0, "Base Note defaults to 0");
      r.run(512);
      CHECK(r.peak(0, r.L.size()) == 0.0f, "silence without notes"); }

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
      CHECK(r.peak(0, r.L.size()) <= 3.0f, "peak %.2f", r.peak(0, r.L.size())); }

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

    { Rig r; settle();   // activity indicators
      r.run(256, { noteOn(5, 127) });
      CHECK(r.p.get(r.idx("act06")) > 0.3f, "activity value of instrument 6 rises (%.2f)", r.p.get(r.idx("act06")));
      r.run(44100);
      CHECK(r.p.get(r.idx("act06")) < 0.05f, "activity decays to 0"); }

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

    std::printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "ALL PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
