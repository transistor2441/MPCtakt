// Stress test for MPCtakt (0.53.2): the audio thread plays 16 pads without a break while a "host UI" thread changes
// kits (Auto Load on), saves with Save As, opens pages, turns knobs and reads every parameter's text, as the MPC does.
// Meant to run under AddressSanitizer / ThreadSanitizer:
//   g++ -std=c++17 -g -O1 -fsanitize=address -fno-omit-frame-pointer -pthread -DMPCTAKT_NO_ENTRY \
//       -I<sdk>/framework -I<sdk>/framework/dsp tests/stress_test.cpp src/tk_decoders.cpp -o stress -ldl
//   MPC_PLUGIN_FOLDER=<project folder with Content/> ./stress [seconds]
#include "../src/MPCtakt.cpp"
#include <atomic>
#include <cstdio>
#include <random>
#include <thread>

int main(int argc, char** argv)
{
    const int seconds = argc > 1 ? std::atoi(argv[1]) : 30;
    MPCtakt p;
    p.prepare(44100.0, 128);
    auto idx = [&](const char* id) { for (int i = 0; i < p.numParams(); ++i) if (p.param(i).id == id) return i; return -1; };
    auto setP = [&](const char* id, float plain) { const int i = idx(id); if (i >= 0) p.setNormalised(i, p.param(i).toNormalised(plain)); };
    const std::string dir = "/tmp/mpctakt_stress_kits";
    std::system(("rm -rf '" + dir + "'").c_str());
    p.setKitsDirForTest(dir);
    std::this_thread::sleep_for(std::chrono::milliseconds(800));

    std::atomic<bool> run{true};
    std::atomic<long> blocks{0};
    std::thread audio([&] {
        double ppq = 0.0; const double bpm = 128.0, sr = 44100.0;
        std::mt19937 rng(1);
        std::vector<float> l(128), r(128); float* outs[2] = { l.data(), r.data() };
        long b = 0;
        while (run.load())
        {
            std::vector<mpc::MidiEvent> ev;
            const double perBlock = 128.0 * bpm / (60.0 * sr);
            const double next = ppq + perBlock;
            for (double s = std::ceil(ppq * 4.0) / 4.0; s < next; s += 0.25)   // 16ths: a few pads on each
            {
                const int off = std::min(127, std::max(0, (int)((s - ppq) / perBlock * 128.0)));
                for (int k = 0; k < 16; ++k)
                    if ((rng() % 3) == 0)
                    {
                        mpc::MidiEvent e; e.sampleOffset = off; e.data[0] = 0x90; e.data[1] = (uint8_t)k; e.data[2] = (uint8_t)(60 + rng() % 67); e.size = 3; ev.push_back(e);
                        mpc::MidiEvent o = e; o.data[0] = 0x80; o.data[2] = 0; o.sampleOffset = std::min(127, off + 40); ev.push_back(o);
                    }
            }
            std::sort(ev.begin(), ev.end(), [](const mpc::MidiEvent& a, const mpc::MidiEvent& c) { return a.sampleOffset < c.sampleOffset; });
            mpc::ProcessContext c; c.outputs = outs; c.numOutputs = 2; c.numFrames = 128; c.sampleRate = sr;
            c.transport.valid = true; c.transport.playing = true; c.transport.ppqValid = true; c.transport.tempoValid = true; c.transport.ppqPos = ppq; c.transport.bpm = bpm;
            c.midi = ev.data(); c.numMidiEvents = (int)ev.size();
            p.process(c);
            for (float v : l) if (!std::isfinite(v)) { std::printf("NON-FINITE OUTPUT at block %ld\n", b); break; }
            ppq = next; ++b; blocks.store(b);
            if (b % 8 == 0) std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
    });

    // the host's UI thread
    std::mt19937 rng(7);
    const char* probes[] = {"probek", "probesi", "probew", "probeg", "probem", "probemu", "probee", "probec", "probed", "probef", "probeo", "probeq", "prober", "probes", "probesa", "probesb", "probestr", "probelv", "probesv", "probemv"};
    const int nProbes = (int)(sizeof probes / sizeof probes[0]);
    int probeIdx[32]; for (int i = 0; i < nProbes; ++i) probeIdx[i] = idx(probes[i]);
    const int nParams = p.numParams();
    const auto t0 = std::chrono::steady_clock::now();
    long saves = 0, loads = 0, texts = 0;
    setP("autoLoad", 1.0f);
    setP("oxicolors", 1.0f);
    int step = 0;
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(seconds))
    {
        ++step;
        // every parameter's text, as a page redraw does (a slice each time)
        std::string t;
        for (int k = 0; k < 300; ++k) { const int i = (int)(rng() % (unsigned)nParams); p.formatValue(i, p.get(i), t); ++texts; }
        switch (step % 9)
        {
            case 0: { const int pi = probeIdx[rng() % (unsigned)nProbes]; if (pi >= 0) { p.setNormalised(pi, (float)(rng() % 100) / 100.0f); p.formatValue(pi, p.get(pi), t); } break; }
            case 1: setP("kitProg", (float)(1 + rng() % 8)); ++loads; break;                      // Auto Load: a kit (or an empty slot)
            case 2: setP("kitsaveas", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(30)); setP("kitsaveas", 0.0f); ++saves; break;
            case 3: { char id[8]; std::snprintf(id, sizeof id, "smp%02d", 1 + (int)(rng() % 16)); setP(id, (float)(rng() % 40)); break; }
            case 4: { char id[8]; std::snprintf(id, sizeof id, "pit%02d", 1 + (int)(rng() % 16)); setP(id, (float)((int)(rng() % 25) - 12)); break; }
            case 5: setP("curInst", (float)(1 + rng() % 16)); break;
            case 6: setP("kitBank", (float)(rng() % 2)); ++loads; break;
            case 7: { const int i = (int)(rng() % (unsigned)nParams); p.setNormalised(i, p.fromHost(i, (float)(rng() % 1000) / 1000.0f)); break; }   // any knob (0.57: as the host sets it)
            case 8: setP("kitSave", 1.0f); std::this_thread::sleep_for(std::chrono::milliseconds(30)); setP("kitSave", 0.0f); ++saves; break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(rng() % 25));
    }
    run.store(false);
    audio.join();
    std::printf("stress: %ld blocks (%.1f s of audio), %ld kit changes, %ld saves, %ld texts\n", blocks.load(), blocks.load() * 128.0 / 44100.0, loads, saves, texts);
    return 0;
}
