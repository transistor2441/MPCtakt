// MPCtakt - PROTOTYPE 0.2: 16-instrument sample player.
//
// Goals of this prototype (see docs/phase0.md):
//   * validate the audio engine design on the MPC: 16 instruments, polyphony, velocity,
//     Start/End, Reverse, pitch, ADSR, Gate/One Shot, hot swap of samples without blocking audio;
//   * validate that WAV files can be read from the plugin's Content/Samples folder (or from a
//     folder named in Content/samples_path.txt) by a worker thread, never by the audio thread;
//   * test what the MPC screen can show live (page ACT: 16 activity knobs driven by parameter values).
//
// Parameter layout (fixed; ids never change, see docs/phase0.md):
//   [0..15]   page MAIN : Proto, Base Note, Learn Base, Master, Refresh, Samples
//   [16..31]  page ACT  : Act 01..16   (display-only, set by the audio thread)
//   [32.. ]   one page per setting, 16 knobs each = one knob per instrument:
//             Sample, Level, Pitch, Start, End, Attack, Decay, Sustain, Release, Reverse, Mode
//
// Notes: instrument k answers to MIDI note (Base Note + k), k = 0..15. Base Note defaults to 0
// (the first pad of Pad Perform "Chromatic, C, lowest octave, bank A").

#include "mpc_plugin.h"
#include "dsp/adsr.h"
#include "dsp/wav.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
  #include <dirent.h>
#endif

namespace {

constexpr int   kInst            = 16;
constexpr int   kVoicesPerInst   = 4;
constexpr int   kMaxSamples      = 127;       // size of the Sample parameter range (0 = none)
constexpr int   kFadeFrames      = 64;        // fade-out at the end of the played region (no click)
constexpr double kMaxSampleSec   = 60.0;      // longer files are truncated (RAM budget)

// ---- parameter layout -------------------------------------------------------------------------
enum Global { gProto = 0, gBase, gLearn, gMaster, gRefresh, gSamples, kNumGlobal = 16 };
constexpr int kActBase  = kNumGlobal;                 // 16..31
constexpr int kPageBase = kNumGlobal + kInst;         // 32..
enum Page { pSample = 0, pLevel, pPitch, pStart, pEnd, pAttack, pDecay, pSustain, pRelease, pReverse, pMode, kNumPages };
constexpr int kNumParams = kPageBase + kNumPages * kInst;
inline int pidx(Page p, int inst) { return kPageBase + (int)p * kInst + inst; }

const char* const kPageShort[kNumPages] = { "Sample", "Level", "Pitch", "Start", "End", "Attack", "Decay",
                                            "Sustain", "Release", "Reverse", "Mode" };
const char* const kPageId[kNumPages]    = { "smp", "lvl", "pit", "sta", "end", "atk", "dec", "sus", "rel", "rev", "mode" };

// ---- a loaded sample (immutable once published) -----------------------------------------------
struct Sample
{
    std::vector<float> l, r;          // r empty for mono
    int frames = 0;
    std::atomic<int> refs{0};         // voices currently reading from it
};

struct Voice
{
    bool    active = false;
    Sample* smp = nullptr;
    double  pos = 0, inc = 1, regStart = 0, regEnd = 0;
    bool    reverse = false, gate = false;
    float   gain = 0;
    uint32_t age = 0;
    mpc::dsp::ADSR env;
};

} // namespace

class MPCtakt : public mpc::Plugin
{
public:
    MPCtakt() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::intParam ("proto",   "Proto",     0, 9, 2));            // param 0: harmless (MPC nudges it)
        addParam(mpc::intParam ("baseNote","Base Note", 0, 111, 0));
        addParam(mpc::boolParam("learn",   "Learn Base", false));
        addParam(mpc::floatParam("master", "Master",    0.0f, 1.0f, 0.8f, "", 2));
        addParam(mpc::boolParam("refresh", "Refresh",   false));
        addParam(mpc::intParam ("samples", "Samples",   0, 999, 0));
        for (int i = (int)gSamples + 1; i < kNumGlobal; ++i)
        {
            char id[16], nm[16]; std::snprintf(id, sizeof id, "spare%02d", i); std::snprintf(nm, sizeof nm, "Spare %02d", i);
            addParam(mpc::intParam(id, nm, 0, 1, 0));
        }
        for (int i = 0; i < kInst; ++i)
        {
            char id[24], nm[24]; std::snprintf(id, sizeof id, "act%02d", i + 1); std::snprintf(nm, sizeof nm, "Act %02d", i + 1);
            mpc::Param p = mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 2);
            p.automatable = false;
            addParam(p);
        }
        for (int pg = 0; pg < kNumPages; ++pg)
            for (int i = 0; i < kInst; ++i)
            {
                char id[24], nm[24];
                std::snprintf(id, sizeof id, "%s%02d", kPageId[pg], i + 1);
                std::snprintf(nm, sizeof nm, "%s %02d", kPageShort[pg], i + 1);
                addParam(makePageParam((Page)pg, id, nm, i));
            }

        scanSamples();
        {   // built-in preset = defaults (instrument k plays file k+1 when it exists)
            std::vector<float> d; for (int i = 0; i < kNumParams; ++i) d.push_back(param(i).def);
            addProgram("Default", d);
        }
        for (int i = 0; i < kInst; ++i) { for (int v = 0; v < kVoicesPerInst; ++v) voices_[i][v].env.setSampleRate(44100.0); }
        running_.store(true);
        worker_ = std::thread([this] { workerLoop(); });
    }

    ~MPCtakt() override
    {
        running_.store(false);
        if (worker_.joinable()) worker_.join();
        for (int i = 0; i < kInst; ++i) { delete published_[i].load(); }
        for (auto& r : retired_) delete r.first;
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)maxBlockSize;
        sampleRate_.store((float)sampleRate);
        for (int i = 0; i < kInst; ++i) for (int v = 0; v < kVoicesPerInst; ++v) voices_[i][v].env.setSampleRate(sampleRate);
        set(gSamples, (float)files_.size());
        reset();
    }

    void reset() override
    {
        for (int i = 0; i < kInst; ++i)
            for (int v = 0; v < kVoicesPerInst; ++v) killVoice(voices_[i][v]);
    }

    // Custom value text (read by the MPC once when the page is opened).
    bool formatValue(int index, float plain, std::string& out) override
    {
        if (index < kPageBase || index >= kNumParams) return false;
        const int rel = index - kPageBase;
        const Page pg = (Page)(rel / kInst);
        const int inst = rel % kInst;
        char buf[32];
        if (pg == pSample)
        {
            const int k = (int)std::lround(plain);
            if (k <= 0 || k > (int)names_.size()) { out = "-"; return true; }
            out = names_[(size_t)k - 1].substr(0, 8); return true;
        }
        if (pg == pStart || pg == pEnd)
        {
            const double ms = (double)plain * (double)lenFrames_[inst].load() * 1000.0 / 44100.0;
            if (ms >= 10000.0) std::snprintf(buf, sizeof buf, "%.1f s", ms / 1000.0);
            else               std::snprintf(buf, sizeof buf, "%d ms", (int)std::lround(ms));
            out = buf; return true;
        }
        return false;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        base_ = (int)std::lround(get(gBase));
        const float masterTarget = get(gMaster);

        int cursor = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int at = std::min(std::max(ev.sampleOffset, 0), n);
            if (at > cursor) { render(outL, outR, cursor, at); cursor = at; }
            handleMidi(ev);
        }
        if (cursor < n) render(outL, outR, cursor, n);

        // master gain (smoothed) and activity decay
        float m = master_;
        const float decay = std::exp(-(float)n / (0.15f * sampleRate_.load()));
        for (int i = 0; i < n; ++i)
        {
            m += (masterTarget - m) * 0.002f;
            outL[i] *= m;
            if (outR != outL) outR[i] *= m;
        }
        master_ = m;
        for (int k = 0; k < kInst; ++k)
        {
            act_[k] *= decay; if (act_[k] < 0.02f) act_[k] = 0.0f;
            if (std::fabs(act_[k] - shownAct_[k]) > 0.03f || (act_[k] == 0.0f && shownAct_[k] != 0.0f))
            { shownAct_[k] = act_[k]; set(kActBase + k, act_[k]); }
        }
        if (outR == outL) return;
    }

private:
    // ---- construction helpers ----------------------------------------------------------------
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "MPCtakt"; info.vendor = "transistor2441";
        info.uniqueId = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version = 2000; info.isInstrument = true;
        info.numInputs = 0; info.numOutputs = 2; info.tailSamples = 0;
        return info;
    }
    static constexpr char kUid[5] = "Tzdu";

    static mpc::Param makePageParam(Page pg, const char* id, const char* nm, int inst)
    {
        switch (pg)
        {
            case pSample:  return mpc::intParam(id, nm, 0, kMaxSamples, inst + 1);
            case pLevel:   return mpc::floatParam(id, nm, 0.0f, 1.0f, 0.8f, "", 2);
            case pPitch:   return mpc::floatParam(id, nm, -24.0f, 24.0f, 0.0f, "st", 1);
            case pStart:   return mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f, "", 3);
            case pEnd:     return mpc::floatParam(id, nm, 0.0f, 1.0f, 1.0f, "", 3);
            case pAttack:  return mpc::logParam(id, nm, 1.0f, 2000.0f, 1.0f, "ms", 0);
            case pDecay:   return mpc::logParam(id, nm, 5.0f, 5000.0f, 300.0f, "ms", 0);
            case pSustain: return mpc::floatParam(id, nm, 0.0f, 1.0f, 1.0f, "", 2);
            case pRelease: return mpc::logParam(id, nm, 5.0f, 5000.0f, 30.0f, "ms", 0);
            case pReverse: return mpc::boolParam(id, nm, false);
            case pMode:    return mpc::choiceParam(id, nm, {"One Shot", "Gate"}, 0);
            default:       return mpc::floatParam(id, nm, 0.0f, 1.0f, 0.0f);
        }
    }

    void scanSamples()
    {
        std::string root = mpc::contentPath("Samples");
        std::string cfg;
        if (mpc::readTextFile(mpc::contentPath("samples_path.txt"), cfg))
        {
            while (!cfg.empty() && (cfg.back() == '\n' || cfg.back() == '\r' || cfg.back() == ' ')) cfg.pop_back();
            size_t nl = cfg.find('\n'); if (nl != std::string::npos) cfg = cfg.substr(0, nl);
            if (!cfg.empty()) root = cfg;
        }
        samplesDir_ = root;
#if !defined(_WIN32)
        if (DIR* d = opendir(root.c_str()))
        {
            std::vector<std::string> list;
            while (dirent* e = readdir(d))
            {
                std::string nm = e->d_name;
                if (nm.size() > 4 && nm[0] != '.')
                {
                    std::string ext = nm.substr(nm.size() - 4);
                    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
                    if (ext == ".wav") list.push_back(nm);
                }
            }
            closedir(d);
            std::sort(list.begin(), list.end(), [](const std::string& a, const std::string& b) {
                std::string x = a, y = b;
                for (char& c : x) c = (char)std::tolower((unsigned char)c);
                for (char& c : y) c = (char)std::tolower((unsigned char)c);
                return x < y; });
            if ((int)list.size() > kMaxSamples) list.resize(kMaxSamples);
            files_ = list;
        }
#endif
        for (const std::string& f : files_)
        {
            std::string nm = f.substr(0, f.size() - 4);
            names_.push_back(nm);
        }
        mpc::log("MPCtakt: %d samples in %s", (int)files_.size(), root.c_str());
    }

    // ---- worker thread: loads samples, frees retired ones, optional display refresh -----------
    void workerLoop()
    {
        int loadedIdx[kInst]; for (int& v : loadedIdx) v = -1;
        auto lastRefresh = std::chrono::steady_clock::now();
        while (running_.load())
        {
            for (int i = 0; i < kInst; ++i)
            {
                const int want = (int)std::lround(get(pidx(pSample, i)));
                if (want != loadedIdx[i])
                {
                    loadedIdx[i] = want;
                    Sample* s = (want > 0 && want <= (int)files_.size()) ? loadFile(files_[(size_t)want - 1]) : nullptr;
                    Sample* old = published_[i].exchange(s, std::memory_order_acq_rel);
                    lenFrames_[i].store(s ? s->frames : 0);
                    if (old) retired_.push_back({old, std::chrono::steady_clock::now()});
                }
            }
            const auto now = std::chrono::steady_clock::now();
            for (size_t k = 0; k < retired_.size();)
            {
                const bool old = now - retired_[k].second > std::chrono::seconds(2);
                if (old && retired_[k].first->refs.load() == 0) { delete retired_[k].first; retired_.erase(retired_.begin() + (long)k); }
                else ++k;
            }
            if (get(gRefresh) >= 0.5f && now - lastRefresh > std::chrono::milliseconds(500))
            { lastRefresh = now; requestDisplayUpdate(); }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    Sample* loadFile(const std::string& file)
    {
        dsp::WavData w;
        if (!dsp::loadWav(samplesDir_ + "/" + file, w) || w.numFrames() == 0) { mpc::log("MPCtakt: cannot load %s", file.c_str()); return nullptr; }
        const double sr = (double)sampleRate_.load();
        const double ratio = w.sampleRate / sr;
        size_t srcFrames = w.numFrames();
        const size_t maxSrc = (size_t)(kMaxSampleSec * w.sampleRate);
        if (srcFrames > maxSrc) srcFrames = maxSrc;
        const size_t outFrames = (size_t)((double)srcFrames / ratio);
        if (outFrames < 2) return nullptr;
        std::unique_ptr<Sample> s(new Sample());
        const int nch = w.numChannels() >= 2 ? 2 : 1;
        s->l.resize(outFrames); if (nch == 2) s->r.resize(outFrames);
        for (size_t i = 0; i < outFrames; ++i)
        {
            const double p = (double)i * ratio; size_t i0 = (size_t)p; const double f = p - (double)i0;
            size_t i1 = std::min(i0 + 1, srcFrames - 1); if (i0 >= srcFrames) i0 = srcFrames - 1;
            s->l[i] = (float)(w.channels[0][i0] * (1.0 - f) + w.channels[0][i1] * f);
            if (nch == 2) s->r[i] = (float)(w.channels[1][i0] * (1.0 - f) + w.channels[1][i1] * f);
        }
        s->frames = (int)outFrames;
        return s.release();
    }

    // ---- audio thread -------------------------------------------------------------------------
    void killVoice(Voice& v)
    {
        if (v.active && v.smp) v.smp->refs.fetch_sub(1);
        v.active = false; v.smp = nullptr; v.env.reset();
    }

    void handleMidi(const mpc::MidiEvent& e)
    {
        if (e.isNoteOn())
        {
            if (get(gLearn) >= 0.5f) { base_ = e.note(); set(gBase, (float)base_); set(gLearn, 0.0f); }
            const int k = e.note() - base_;
            if (k >= 0 && k < kInst) trigger(k, e.velocity());
        }
        else if (e.isNoteOff())
        {
            const int k = e.note() - base_;
            if (k >= 0 && k < kInst)
                for (int v = 0; v < kVoicesPerInst; ++v)
                    if (voices_[k][v].active && voices_[k][v].gate) voices_[k][v].env.noteOff();
        }
    }

    void trigger(int k, int velocity)
    {
        Sample* s = published_[k].load(std::memory_order_acquire);
        if (!s || s->frames < 4) return;
        int slot = -1; uint32_t oldest = 0xFFFFFFFFu;
        for (int v = 0; v < kVoicesPerInst; ++v)
        {
            if (!voices_[k][v].active) { slot = v; break; }
            if (voices_[k][v].age < oldest) { oldest = voices_[k][v].age; slot = v; }
        }
        Voice& vo = voices_[k][slot];
        killVoice(vo);

        double st = (double)get(pidx(pStart, k)), en = (double)get(pidx(pEnd, k));
        st = std::min(std::max(st, 0.0), 1.0); en = std::min(std::max(en, 0.0), 1.0);
        double a = st * s->frames, b = en * s->frames;
        if (b < a + 32.0) { if (a + 32.0 <= s->frames) b = a + 32.0; else { b = s->frames; a = b - 32.0; } }

        s->refs.fetch_add(1);
        vo.smp = s; vo.active = true; vo.age = ++ageCounter_;
        vo.regStart = a; vo.regEnd = b;
        vo.reverse = get(pidx(pReverse, k)) >= 0.5f;
        vo.gate = get(pidx(pMode, k)) >= 0.5f;
        vo.pos = vo.reverse ? b - 1.0 : a;
        vo.inc = std::pow(2.0, (double)get(pidx(pPitch, k)) / 12.0);
        const float lvl = get(pidx(pLevel, k));
        vo.gain = lvl * lvl * ((float)velocity / 127.0f);
        vo.env.set(get(pidx(pAttack, k)), get(pidx(pDecay, k)), get(pidx(pSustain, k)), get(pidx(pRelease, k)));
        vo.env.reset(); vo.env.noteOn();
        act_[k] = std::max(act_[k], 0.3f + 0.7f * (float)velocity / 127.0f);
    }

    void render(float* outL, float* outR, int from, int to)
    {
        for (int k = 0; k < kInst; ++k)
            for (int v = 0; v < kVoicesPerInst; ++v)
            {
                Voice& vo = voices_[k][v];
                if (!vo.active) continue;
                const Sample* s = vo.smp;
                const float* L = s->l.data();
                const float* R = s->r.empty() ? L : s->r.data();
                const int last = s->frames - 1;
                for (int i = from; i < to; ++i)
                {
                    const double remaining = vo.reverse ? (vo.pos - vo.regStart) : (vo.regEnd - vo.pos);
                    if (remaining <= 0.0) { killVoice(vo); break; }
                    const float env = vo.env.process();
                    if (!vo.env.isActive()) { killVoice(vo); break; }
                    int i0 = (int)vo.pos; if (i0 < 0) i0 = 0; if (i0 > last) i0 = last;
                    const int i1 = i0 < last ? i0 + 1 : last;
                    const float f = (float)(vo.pos - (double)i0);
                    const float sl = L[i0] + (L[i1] - L[i0]) * f;
                    const float sr = R[i0] + (R[i1] - R[i0]) * f;
                    const float fade = remaining < (double)kFadeFrames ? (float)(remaining / kFadeFrames) : 1.0f;
                    const float g = env * fade * vo.gain;
                    outL[i] += sl * g; if (outR != outL) outR[i] += sr * g;
                    vo.pos += vo.reverse ? -vo.inc : vo.inc;
                }
            }
    }

    // ---- state ---------------------------------------------------------------------------------
    Voice voices_[kInst][kVoicesPerInst];
    uint32_t ageCounter_ = 0;
    int   base_ = 0;
    float master_ = 0.8f;
    float act_[kInst] = {}, shownAct_[kInst] = {};
    std::atomic<Sample*> published_[kInst] = {};
    std::atomic<int>     lenFrames_[kInst] = {};
    std::atomic<float>   sampleRate_{44100.0f};
    std::atomic<bool>    running_{false};
    std::thread          worker_;
    std::vector<std::pair<Sample*, std::chrono::steady_clock::time_point>> retired_;  // worker thread only
    std::string samplesDir_;
    std::vector<std::string> files_, names_;
};

MPC_PLUGIN_ENTRY(MPCtakt)
