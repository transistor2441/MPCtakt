// MPCtakt - PROTOTYPE 0.14: 16-instrument sample player with a "current instrument" editor page.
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
//   [32..207] one page per setting, 16 knobs each = one knob per instrument:
//             Sample, Level, Pitch, Start, End, Attack, Decay, Sustain, Release, Reverse, Mode
//   [208..220] EDIT page: Cur Inst + one proxy per setting. The proxies always show/edit the instrument
//             that was played last (or chosen with Cur Inst); a worker thread copies values both ways.
//   [223..238] Out 01..16: where each instrument goes (Main = this plugin's own output, Bus 1..16 = shared-memory bus
//             read by a "MPCtakt Out" plugin on another track), [239] EDIT proxy of Out, [240] Align.
//   [221]     Sync: how the plugin tells the MPC that the proxies changed (Off / Automate / Display / Both / Timer).
//
// Notes: instrument k answers to MIDI note (Base Note + k), k = 0..15. Base Note defaults to 0
// (the first pad of Pad Perform "Chromatic, C, lowest octave, bank A").

#include "mpc_plugin.h"
#include "tk_env.h"
#include "dsp/wav.h"
#include "../common/mpctakt_bus.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
  #include <dirent.h>
#endif

namespace {

constexpr int   kInst            = 16;
constexpr int   kVoicesPerInst   = 6;        // voice slots per instrument (4 audible + 2 for stolen voices fading out)
constexpr int   kMaxAudible      = 4;
constexpr int   kStealFrames     = 96;       // fade-out of a stolen voice (2 ms): no click when a pad is hit fast
constexpr int   kMaxSamples      = 127;       // size of the Sample parameter range (0 = none)
constexpr int   kFadeFrames      = 64;        // fade-out at the end of the played region (no click)
constexpr double kMaxSampleSec   = 60.0;      // longer files are truncated (RAM budget)

// ---- parameter layout -------------------------------------------------------------------------
enum Global { gProto = 0, gBase, gLearn, gMaster, gRefresh, gSamples, kNumGlobal = 16 };
[[maybe_unused]] constexpr int kActBase = kNumGlobal;   // 16..31 (reserved, unused since 0.3)
constexpr int kPageBase = kNumGlobal + kInst;         // 32..
enum Page { pSample = 0, pLevel, pPitch, pStart, pEnd, pAttack, pDecay, pSustain, pRelease, pReverse, pMode, kNumPages };
constexpr int kEditBase  = kPageBase + kNumPages * kInst;   // 208: "current instrument" editor, appended (ids stay stable)
constexpr int kCurInst   = kEditBase;                       // 1..16: instrument shown by the editor page
constexpr int kSync      = kEditBase + 1 + kNumPages;       // how the plugin tells the MPC that values changed
constexpr int kFollow    = kSync + 1;                       // does the EDIT page follow the played pads? (Always / Stopped / Locked)
constexpr int kHold      = kSync + 2;                       // seconds the EDIT page stays on an instrument after you touched it
constexpr int kOutBase   = kHold + 1;                       // 223..238: Out 01..16 (0 = Main, 1..16 = Bus 1..16)
constexpr int kEOut      = kOutBase + kInst;                // 239: EDIT proxy of the Out setting
constexpr int kAlign     = kEOut + 1;                       // 240: delay the direct output by one block when buses are used (Auto / Off)
constexpr int kLiveCnt   = kAlign + 1;                      // 241: note-ons flagged "played live" by the host (diagnostic)
constexpr int kSeqCnt    = kAlign + 2;                      // 242: note-ons without that flag (diagnostic)
constexpr int kPlayZero  = kAlign + 3;                      // 243: note-ons at block offset 0 while playing (diagnostic)
constexpr int kPlayOther = kAlign + 4;                      // 244: note-ons at another offset while playing (diagnostic)
constexpr int kPressCnt  = kAlign + 5;                      // 245: aftertouch / pressure messages (diagnostic)
constexpr int kSelNotes  = kAlign + 6;                      // 246: notes Base+24..Base+39 select an instrument without playing it
constexpr int kOnTick    = kAlign + 7;                      // 247: offset-0 notes rejected because they sit exactly on a sequencer tick
constexpr int kLastWhy   = kAlign + 8;                      // 248: why the EDIT page last changed instrument (diagnostic)
constexpr int kPadRule   = kAlign + 9;                      // 249: Fast = select on note-on at offset 0, Safe = also require the note-off at offset 0
constexpr int kTickDist  = kAlign + 10;                     // 250: distance of the last offset-0 note to a 960 PPQN tick, 1/10 sample (9999 = no ppq)
constexpr int kOffZero   = kAlign + 11;                     // 251: note-offs at offset 0 while playing (diagnostic)
constexpr int kOffOther  = kAlign + 12;                     // 252: note-offs at another offset while playing (diagnostic)
// 0.11: per-instrument Mute, Solo, Pan, Choke group, Mono (16 each), then their EDIT proxies
enum Extra { xMute = 0, xSolo, xPan, xChoke, xMono, kNumExtras };
constexpr int kExtraBase = kAlign + 13;                     // 253..332
inline int xidx(Extra x, int inst) { return kExtraBase + (int)x * 16 + inst; }
constexpr int kEExtra    = kExtraBase + kNumExtras * 16;    // 333..337: EDIT proxies of the extras
// 0.11: page WAVE (display only, recomputed by the worker thread, see updateWave())
constexpr int kWaveX     = kEExtra + kNumExtras;            // 338: (0.11 touch surface, unused since 0.12: Start / End have their own handles)
constexpr int kWaveY     = kWaveX + 1;                      // 339: (unused since 0.12)
constexpr int kWCols     = 192;                             // waveform columns (skin: 6 px each)
constexpr int kWLevels   = 28;                              // bar heights per colour (frame = colour * kWLevels + height)
constexpr int kELevels   = 24;                              // envelope heights; a column draws a vertical segment lo..hi
constexpr int kEFrames   = 1 + kELevels * (kELevels + 1) / 2; // frame 0 = nothing, then one frame per (lo, hi) pair
constexpr int kWaveCol0  = kWaveY + 1;                      // 340..531: waveform columns
constexpr int kEnvCol0   = kWaveCol0 + kWCols;              // 532..723: envelope columns
// 0.13: envelope curves (-1..+1) per instrument for Attack / Decay / Release, then their EDIT mirrors
enum Curve { cAttack = 0, cDecay, cRelease, kNumCurves };
constexpr int kCurveBase = kEnvCol0 + kWCols;              // 724..771
inline int cidx(Curve c, int inst) { return kCurveBase + (int)c * 16 + inst; }
constexpr int kECurve    = kCurveBase + kNumCurves * 16;   // 772..774: EDIT mirrors
// 0.14: page WAVE zoom and handles (the handles are view positions 0..1 that the worker converts both ways)
constexpr int kZoom      = kECurve + kNumCurves;            // 775: 1x .. 32x
constexpr int kZoomOn    = kZoom + 1;                       // 776: zoom centred on Start / End
constexpr int kHS        = kZoom + 2;                       // 777: handle S (Start), view position
[[maybe_unused]] constexpr int kHE = kZoom + 3;                       // 778: handle E (End)
[[maybe_unused]] constexpr int kHA = kZoom + 4;                       // 779: handle A (end of the attack)
[[maybe_unused]] constexpr int kHD = kZoom + 5;                       // 780: handle D (end of the decay)
constexpr int kNumParams = kZoom + 6;
constexpr int kSyncCount = 11 + 1 + 5 + 3;                  // settings mirrored by the EDIT page: 11 pages + Out + 5 extras + 3 curves
constexpr int kMaxBlock  = 1024;                            // largest block routed to buses (hosts use 32..512)
inline int pidx(Page p, int inst) { return kPageBase + (int)p * kInst + inst; }
inline int eidx(Page p) { return kEditBase + 1 + (int)p; }  // editor proxy of a setting


inline int realIdx(int j, int inst)
{
    if (j < kNumPages) return pidx((Page)j, inst);
    if (j == kNumPages) return kOutBase + inst;
    if (j < kNumPages + 6) return kAlign + 13 + (j - kNumPages - 1) * 16 + inst;            // extras
    return kCurveBase + (j - kNumPages - 6) * 16 + inst;                                       // curves
}
inline int proxyIdx(int j)
{
    if (j < kNumPages) return eidx((Page)j);
    if (j == kNumPages) return kEOut;
    if (j < kNumPages + 6) return kAlign + 13 + 5 * 16 + (j - kNumPages - 1);
    return kECurve + (j - kNumPages - 6);                                                      // curve mirrors
}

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
    int     bus = 0;                  // 0 = main output, 1..8 = shared-memory bus
    int     stealLeft = 0;            // > 0: voice was stolen and is fading out
    float   gain = 0;
    uint32_t age = 0;
    tk::Env env;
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

        {
            addParam(mpc::intParam("curInst", "Cur Inst", 1, kInst, 1));
            for (int pg = 0; pg < kNumPages; ++pg)
            {
                char id[24]; std::snprintf(id, sizeof id, "e_%s", kPageId[pg]);
                addParam(makePageParam((Page)pg, id, kPageShort[pg], 0));
            }
            addParam(mpc::choiceParam("sync", "Sync", {"Off", "Automate", "Display", "Both", "Timer"}, 1));
            addParam(mpc::choiceParam("follow", "Follow", {"Always", "Stopped", "Locked", "Pads"}, 3));
            addParam(mpc::intParam("hold", "Hold (s)", 0, 10, 4));
            std::vector<std::string> outNames = {"Main"};
            for (int b = 1; b <= tktbus::kBuses; ++b) outNames.push_back("Bus " + std::to_string(b));
            for (int i = 0; i < kInst; ++i)
            {
                char id[24], nm[24]; std::snprintf(id, sizeof id, "out%02d", i + 1); std::snprintf(nm, sizeof nm, "Out %02d", i + 1);
                addParam(mpc::choiceParam(id, nm, outNames, 0));
            }
            addParam(mpc::choiceParam("e_out", "Out", outNames, 0));
            addParam(mpc::choiceParam("align", "Align", {"Auto", "Off"}, 0));
            { mpc::Param q = mpc::intParam("liveCnt", "Live Notes", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("seqCnt",  "Seq Notes",  0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("playZero",  "Ofs0 Play", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("playOther", "OfsX Play", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("pressCnt",  "Pressure",  0, 9999, 0); q.automatable = false; addParam(q); }
            addParam(mpc::choiceParam("selNotes", "Sel Notes", {"Off", "On"}, 1));
            { mpc::Param q = mpc::intParam("onTick", "On Tick", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::choiceParam("lastWhy", "Last Sel", {"-", "Stopped", "Ofs 0", "Pressure", "Sel Note", "Flag", "Always", "Cur Inst", "Release"}, 0); q.automatable = false; addParam(q); }
            addParam(mpc::choiceParam("padRule", "Pad Rule", {"Fast", "Safe"}, 1));
            { mpc::Param q = mpc::intParam("tickDist", "Tick Dist", 0, 9999, 9999); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("offZero",  "Off0 Play", 0, 9999, 0); q.automatable = false; addParam(q); }
            { mpc::Param q = mpc::intParam("offOther", "OffX Play", 0, 9999, 0); q.automatable = false; addParam(q); }
            const char* xid[kNumExtras] = {"mute", "solo", "pan", "choke", "mono"};
            const char* xnm[kNumExtras] = {"Mute", "Solo", "Pan", "Choke", "Mono"};
            std::vector<std::string> chokes = {"Off"};
            for (int g = 1; g <= 8; ++g) chokes.push_back("Grp " + std::to_string(g));
            auto makeExtra = [&](int x, const char* id, const char* nm) -> mpc::Param {
                switch (x)
                {
                    case xMute:  return mpc::choiceParam(id, nm, {"Off", "Muted"}, 0);
                    case xSolo:  return mpc::choiceParam(id, nm, {"Off", "Solo"}, 0);
                    case xPan:   return mpc::floatParam(id, nm, -1.0f, 1.0f, 0.0f, "", 2);
                    case xChoke: return mpc::choiceParam(id, nm, chokes, 0);
                    default:     return mpc::choiceParam(id, nm, {"Stereo", "Mono"}, 0);
                }
            };
            for (int x = 0; x < kNumExtras; ++x)
                for (int i = 0; i < kInst; ++i)
                {
                    char id[24], nm[24]; std::snprintf(id, sizeof id, "%s%02d", xid[x], i + 1); std::snprintf(nm, sizeof nm, "%s %02d", xnm[x], i + 1);
                    addParam(makeExtra(x, id, nm));
                }
            for (int x = 0; x < kNumExtras; ++x)
            {
                char id[24]; std::snprintf(id, sizeof id, "e_%s", xid[x]);
                addParam(makeExtra(x, id, xnm[x]));
            }
            auto disp = [&](mpc::Param q) { q.automatable = false; addParam(q); };
            disp(mpc::floatParam("wavex", "Wave X", 0.0f, 1.0f, 0.0f, "", 3));
            disp(mpc::floatParam("wavey", "Wave Y", 0.0f, 1.0f, 0.0f, "", 3));
            for (int c = 0; c < kWCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "wc%03d", c); std::snprintf(nm, sizeof nm, "WC%03d", c); disp(mpc::intParam(id, nm, 0, 2 * kWLevels - 1, 0)); }
            for (int c = 0; c < kWCols; ++c) { char id[16], nm[16]; std::snprintf(id, sizeof id, "ec%03d", c); std::snprintf(nm, sizeof nm, "EC%03d", c); disp(mpc::intParam(id, nm, 0, kEFrames - 1, 0)); }
            const char* cid[kNumCurves] = {"acrv", "dcrv", "rcrv"};
            const char* cnm[kNumCurves] = {"A Curve", "D Curve", "R Curve"};
            const float cdef[kNumCurves] = {0.0f, 0.5f, 0.5f};   // linear attack; decay / release fall fast then slow
            for (int c = 0; c < kNumCurves; ++c)
                for (int i = 0; i < kInst; ++i)
                {
                    char id[24], nm[24]; std::snprintf(id, sizeof id, "%s%02d", cid[c], i + 1); std::snprintf(nm, sizeof nm, "%s %02d", cnm[c], i + 1);
                    addParam(mpc::floatParam(id, nm, -1.0f, 1.0f, cdef[c], "", 2));
                }
            for (int c = 0; c < kNumCurves; ++c)
            {
                char id[24]; std::snprintf(id, sizeof id, "e_%s", cid[c]);
                addParam(mpc::floatParam(id, cnm[c], -1.0f, 1.0f, cdef[c], "", 2));
            }
            addParam(mpc::choiceParam("zoom", "Zoom", {"1x", "2x", "4x", "8x", "16x", "32x"}, 0));
            addParam(mpc::choiceParam("zoomOn", "Zoom On", {"Start", "End"}, 0));
            disp(mpc::floatParam("hs", "H Start", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("he", "H End", 0.0f, 1.0f, 1.0f, "", 4));
            disp(mpc::floatParam("ha", "H Attack", 0.0f, 1.0f, 0.0f, "", 4));
            disp(mpc::floatParam("hd", "H Decay", 0.0f, 1.0f, 0.0f, "", 4));
        }

        bus_ = tktbus::open();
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
        tktbus::close(bus_);
        for (auto& r : retired_) delete r.first;
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void)maxBlockSize;
        sampleRate_.store((float)sampleRate);
        for (int i = 0; i < kInst; ++i) for (int v = 0; v < kVoicesPerInst; ++v) voices_[i][v].env.setSampleRate(sampleRate);
        set(gSamples, (float)files_.size());
        // Wait (bounded, NOT on the audio thread) for the first load pass, so that notes played right after the
        // project opens are not silent. Later sample changes are always loaded in the background.
        for (int i = 0; i < 400 && !initialLoadDone_.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        reset();
    }

    void reset() override
    {
        for (int i = 0; i < kInst; ++i)
            for (int v = 0; v < kVoicesPerInst; ++v) killVoice(voices_[i][v]);
        snapRamps_ = true;
        std::memset(delayL_, 0, sizeof delayL_); std::memset(delayR_, 0, sizeof delayR_); delayN_ = 0;
    }

    // A 4-byte marker in the saved state, only so that the framework calls loadExtraState() at the end of every state
    // load (project, preset, undo): the worker then takes the loaded values as they are (see syncEditor()).
    // Held by the entry wrapper for the whole of a state load (effSetChunk, UI thread), and by the worker for each
    // editor pass: the worker never sees half a load and never writes into one. Not used by the audio thread.
    std::mutex& stateMutex() { return stateMutex_; }
    void saveExtraState(std::vector<uint8_t>& out) override { const uint8_t m[4] = {'T', 'K', '0', '1'}; out.insert(out.end(), m, m + 4); }
    void loadExtraState(const uint8_t* data, size_t size) override { (void)data; (void)size; stateLoaded_.store(true, std::memory_order_release); }

    // Custom value text (read by the MPC once when the page is opened).
    bool formatValue(int index, float plain, std::string& out) override
    {
        if ((index >= kCurveBase && index < kECurve + kNumCurves))
        {
            const int v = (int)std::lround(plain * 100.0f);
            char b[16]; if (v == 0) std::snprintf(b, sizeof b, "Lin"); else std::snprintf(b, sizeof b, "%+d", v);
            out = b; return true;
        }
        {
            const bool isTime = index == eidx(pAttack) || index == eidx(pDecay) || index == eidx(pRelease) ||
                                (index >= pidx(pAttack, 0) && index < pidx(pAttack, 0) + kInst) ||
                                (index >= pidx(pDecay, 0) && index < pidx(pDecay, 0) + kInst) ||
                                (index >= pidx(pRelease, 0) && index < pidx(pRelease, 0) + kInst);
            if (isTime)
            {
                char b[16];
                if (plain >= 1000.0f) std::snprintf(b, sizeof b, "%.2f s", plain / 1000.0f);
                else if (plain >= 10.0f) std::snprintf(b, sizeof b, "%d ms", (int)std::lround(plain));
                else std::snprintf(b, sizeof b, "%.1f ms", plain);
                out = b; return true;
            }
        }
        if ((index >= xidx(xPan, 0) && index < xidx(xPan, 0) + kInst) || index == kEExtra + xPan)
        {
            char b[16]; const int v = (int)std::lround(plain * 50.0f);
            if (v == 0) std::snprintf(b, sizeof b, "C"); else std::snprintf(b, sizeof b, "%s%d", v < 0 ? "L" : "R", std::abs(v));
            out = b; return true;
        }
        if (index == kCurInst)
        {
            const int ci = std::min(std::max((int)std::lround(plain) - 1, 0), kInst - 1);
            const int k = (int)std::lround(get(pidx(pSample, ci)));
            char b[32];
            if (k >= 1 && k <= (int)names_.size()) std::snprintf(b, sizeof b, "%02d %.5s", ci + 1, stripNumber(names_[(size_t)k - 1]).c_str());
            else                                   std::snprintf(b, sizeof b, "%02d -", ci + 1);
            out = b; return true;
        }
        if (index > kEditBase && index < kSync)
        {
            const Page pg = (Page)(index - kEditBase - 1);
            const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
            char b[32];
            if (pg == pSample)
            {
                const int k = (int)std::lround(plain);
                out = (k >= 1 && k <= (int)names_.size()) ? names_[(size_t)k - 1].substr(0, 8) : std::string("-");
                return true;
            }
            if (pg == pStart || pg == pEnd)
            {
                const double ms = (double)plain * (double)lenFrames_[ci].load() * 1000.0 / 44100.0;
                if (ms >= 10000.0) std::snprintf(b, sizeof b, "%.1f s", ms / 1000.0);
                else               std::snprintf(b, sizeof b, "%d ms", (int)std::lround(ms));
                out = b; return true;
            }
            return false;
        }
        if (index < kPageBase || index >= kEditBase) return false;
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
        playing_.store(ctx.transport.valid && ctx.transport.playing, std::memory_order_relaxed);
        blockPpqValid_ = ctx.transport.valid && ctx.transport.ppqValid && ctx.transport.tempoValid && ctx.transport.bpm > 1.0;
        blockPpq_ = ctx.transport.ppqPos; blockBpm_ = ctx.transport.bpm; blockSr_ = ctx.sampleRate > 0 ? ctx.sampleRate : 44100.0;
        base_ = (int)std::lround(get(gBase));
        const float masterTarget = get(gMaster);

        // Buses: always stamp the block so that Out plugins know the instrument is alive, even without routing.
        busOk_ = bus_ != nullptr && n <= kMaxBlock;
        uint64_t busPos = 0;
        if (busOk_)
        {
            busPos = tktbus::begin(bus_, n, tktbus::nowNs());
            for (int b = 0; b < tktbus::kBuses; ++b) { std::memset(busL_[b], 0, sizeof(float) * (size_t)n); std::memset(busR_[b], 0, sizeof(float) * (size_t)n); }
        }

        // Per-instrument gain (mute / solo, smoothed) and pan, as per-frame ramps used by render().
        {
            bool anySolo = false;
            for (int k = 0; k < kInst; ++k) if (get(xidx(xSolo, k)) >= 0.5f) { anySolo = true; break; }
            const int m = std::min(n, kMaxBlock);
            for (int k = 0; k < kInst; ++k)
            {
                const bool on = get(xidx(xMute, k)) < 0.5f && (!anySolo || get(xidx(xSolo, k)) >= 0.5f);
                const float pan = std::min(std::max(get(xidx(xPan, k)), -1.0f), 1.0f);
                const float tl = (on ? 1.0f : 0.0f) * std::min(1.0f, 1.0f - pan), tr = (on ? 1.0f : 0.0f) * std::min(1.0f, 1.0f + pan);
                float gl = instL_[k], gr = instR_[k];
                const float a = snapRamps_ ? 1.0f : 0.005f;   // ~5 ms; jumps straight to the target after a reset
                for (int i = 0; i < m; ++i)
                {
                    gl += (tl - gl) * a; gr += (tr - gr) * a;
                    if (std::fabs(gl - tl) < 1e-6f) gl = tl;      // land exactly on the target (no denormals)
                    if (std::fabs(gr - tr) < 1e-6f) gr = tr;
                    rampL_[k][i] = gl; rampR_[k][i] = gr;
                }
                instL_[k] = gl; instR_[k] = gr;
                mono_[k] = get(xidx(xMono, k)) >= 0.5f;
            }
            snapRamps_ = false;
        }

        int cursor = 0;
        for (int e = 0; e < ctx.numMidiEvents; ++e)
        {
            const mpc::MidiEvent& ev = ctx.midi[e];
            const int at = std::min(std::max(ev.sampleOffset, 0), n);
            if (at > cursor) { render(outL, outR, cursor, at); cursor = at; }
            handleMidi(ev, takeLive(ev));
        }
        if (cursor < n) render(outL, outR, cursor, n);

        // master gain (smoothed) + safety clip on the direct output and on every bus
        float m = master_;
        for (int i = 0; i < n; ++i)
        {
            m += (masterTarget - m) * 0.002f;
            outL[i] = softClip(outL[i] * m);
            if (outR != outL) outR[i] = softClip(outR[i] * m);
            if (busOk_)
                for (int b = 0; b < tktbus::kBuses; ++b) { busL_[b][i] = softClip(busL_[b][i] * m); busR_[b][i] = softClip(busR_[b][i] * m); }
        }
        master_ = m;

        for (int k = 0; k < kInst; ++k) if (candidateFrames_[k] > 0) candidateFrames_[k] = std::max(0, candidateFrames_[k] - n);
        liveCount_.store(0, std::memory_order_release);
        if (busOk_)
        {
            for (int b = 0; b < tktbus::kBuses; ++b) tktbus::put(bus_, b, busPos, busL_[b], busR_[b], n);
            tktbus::commit(bus_, busPos, n);

            // Align: the Out plugins play the instrument's audio one block late, so the direct output is delayed by one
            // block too whenever at least one instrument is routed to a bus. Then every instrument has the same latency.
            bool anyBus = false;
            for (int k = 0; k < kInst; ++k) if (get(kOutBase + k) >= 0.5f) { anyBus = true; break; }
            const bool align = anyBus && get(kAlign) < 0.5f && n <= kMaxBlock;
            if (align)
            {
                for (int i = 0; i < n; ++i)
                {
                    const float l = outL[i], r = outR[i];
                    outL[i] = (delayN_ == n) ? delayL_[i] : 0.0f;
                    if (outR != outL) outR[i] = (delayN_ == n) ? delayR_[i] : 0.0f;
                    delayL_[i] = l; delayR_[i] = r;
                }
                delayN_ = n;
            }
            else delayN_ = 0;
        }
    }

private:
    // Transparent below 0.9, smoothly limited to +-1.0 above (no digital overs when many pads play together).
    static float softClip(float x)
    {
        const float a = std::fabs(x);
        if (a <= 0.9f) return x;
        const float y = 0.9f + 0.1f * std::tanh((a - 0.9f) * 10.0f);
        return x < 0.0f ? -y : y;
    }

    // ---- construction helpers ----------------------------------------------------------------
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "MPCtakt"; info.vendor = "transistor2441";
        info.uniqueId = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version = 14000; info.isInstrument = true;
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
            // 0.13: times start at 0 ms (cubic scale: fine control of short times). Saved ms values load unchanged.
            case pAttack:  return mpc::floatParam(id, nm, 0.0f, 2000.0f, 0.0f, "ms", 0, 1.0f / 3.0f);
            case pDecay:   return mpc::floatParam(id, nm, 0.0f, 5000.0f, 300.0f, "ms", 0, 1.0f / 3.0f);
            case pSustain: return mpc::floatParam(id, nm, 0.0f, 1.0f, 1.0f, "", 2);
            case pRelease: return mpc::floatParam(id, nm, 0.0f, 5000.0f, 30.0f, "ms", 0, 1.0f / 3.0f);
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
        auto lastDisplay = lastRefresh;
        float lastProxy[kSyncCount];
        for (int j = 0; j < kSyncCount; ++j) lastProxy[j] = getNormalised(proxyIdx(j));
        bool displayPending = false;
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
            initialLoadDone_.store(true);
            const auto now = std::chrono::steady_clock::now();
            for (size_t k = 0; k < retired_.size();)
            {
                const bool old = now - retired_[k].second > std::chrono::seconds(2);
                if (old && retired_[k].first->refs.load() == 0) { if (retired_[k].first == peakSample_) peakSample_ = nullptr; if (retired_[k].first == waveSample_) waveSample_ = reinterpret_cast<const Sample*>(1); delete retired_[k].first; retired_.erase(retired_.begin() + (long)k); }
                else ++k;
            }
            {
                std::lock_guard<std::mutex> lock(stateMutex_);   // never during a state load (see lockForStateLoad)
                syncEditor(now, lastRefresh, lastDisplay, lastProxy, displayPending);
                updateWave(now);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    // "03 Clap" -> "Clap" (file names often start with their number)
    static std::string stripNumber(const std::string& n)
    {
        size_t i = 0; while (i < n.size() && std::isdigit((unsigned char)n[i])) ++i;
        while (i < n.size() && (n[i] == ' ' || n[i] == '_' || n[i] == '-')) ++i;
        return i < n.size() ? n.substr(i) : n;
    }

    // Keeps the EDIT page proxies and the real parameters of the current instrument identical.
    // Runs on the worker thread only (never on the audio thread); the audio thread only posts pendingPad_.
    void syncEditor(std::chrono::steady_clock::time_point now, std::chrono::steady_clock::time_point& lastTimer,
                    std::chrono::steady_clock::time_point& lastDisplay, float* lastProxy, bool& displayPending)
    {
        const int mode = (int)std::lround(get(kSync));      // 0 Off, 1 Automate, 2 Display, 3 Both, 4 Timer
        if (stateLoaded_.exchange(false, std::memory_order_acq_rel))
        {
            // A state was just loaded: every value (instruments, EDIT mirrors, Cur Inst) is already consistent.
            // Take it as the new reference and copy nothing, so the load can never be overwritten.
            const int c = std::min(std::max((int)std::lround(get(kCurInst)) - 1, 0), kInst - 1);
            curInst_.store(c);
            for (int j = 0; j < kSyncCount; ++j) lastProxy[j] = getNormalised(proxyIdx(j));
            pendingPad_.store(-1, std::memory_order_release);
            for (int k = 0; k < kInst; ++k) lastRev_[k] = get(pidx(pReverse, k)) >= 0.5f;
            for (int h = 0; h < 4; ++h) hLast_[h] = get(kHS + h);
            handlesFromLoad_ = true;
            waveFromLoad_ = true;
            return;
        }
        // Reverse turned on or off: swap Start and End, so that Start stays the point where playing begins
        // (the S handle moves to the right when the sample plays backwards).
        for (int k = 0; k < kInst; ++k)
        {
            const bool r = get(pidx(pReverse, k)) >= 0.5f;
            if (r == lastRev_[k]) continue;
            lastRev_[k] = r;
            const float a = getNormalised(pidx(pStart, k)), b = getNormalised(pidx(pEnd, k));
            if ((r && a < b) || (!r && a > b)) { setNormalised(pidx(pStart, k), b); setNormalised(pidx(pEnd, k), a); }
        }
        int ci = curInst_.load();
        bool switched = false, realChanged = false;

        // Does the EDIT page follow the pads / the sequencer right now?
        //   Follow: 0 Always, 1 only while the transport is stopped, 2 Locked (only the Cur Inst knob changes it).
        //   After you touch an EDIT knob it also stays put for "Hold (s)" seconds, so a running sequence
        //   cannot pull the page away from what you are editing.
        const int follow = (int)std::lround(get(kFollow));
        const bool held = now < holdUntil_;
        const int raw = pendingPad_.exchange(-1, std::memory_order_acq_rel);
        const int pad = raw < 0 ? -1 : (raw & 0xFF);
        const int why = raw < 0 ? 0 : ((raw >> 12) & 0xF);
        const bool padIsLive = raw >= 0 && (raw & kLiveBit) != 0;
        const bool stopped = !playing_.load(std::memory_order_relaxed);
        // Pads: follow only notes the host flagged as played live. If the host never flags any note (flag not
        // supported), behave like Stopped so the page still follows the pads while the transport is stopped.
        const bool selectNote = raw >= 0 && (raw & kSelBit) != 0;
        // Pads: follow every note while stopped; while playing only the notes that look played by hand
        // (VST realtime flag, or block offset 0 when pads were seen to arrive at offset 0, or pad pressure).
        const bool mayFollow = selectNote || (!held && (follow == 0 || (follow == 1 && stopped) ||
                                                        (follow == 3 && (stopped || padIsLive))));
        {   // diagnostics: written only when they change, so that a loaded state is left alone
            const int vals[9] = { (int)(liveSeen_.load(std::memory_order_relaxed) % 10000), (int)(seqSeen_.load(std::memory_order_relaxed) % 10000),
                                  (int)(playZero_ % 10000), (int)(playOther_ % 10000), (int)(pressCnt_ % 10000), (int)(onTickCnt_ % 10000),
                                  tickDist_, (int)(offZero_ % 10000), (int)(offOther_ % 10000) };
            const int ids[9] = { kLiveCnt, kSeqCnt, kPlayZero, kPlayOther, kPressCnt, kOnTick, kTickDist, kOffZero, kOffOther };
            for (int q = 0; q < 9; ++q) if (vals[q] != diagLast_[q]) { diagLast_[q] = vals[q]; set(ids[q], (float)vals[q]); }
        }
        {   // let the DIAG page refresh by itself (Sync Automate / Both), 4 times a second at most
            const uint32_t sig = liveSeen_.load() + seqSeen_.load() * 7u + playZero_ * 13u + playOther_ * 17u + pressCnt_ * 19u + onTickCnt_ * 23u + (uint32_t)tickDist_ * 29u + offZero_ * 31u + offOther_ * 37u;
            if (sig != diagSig_ && (mode == 1 || mode == 3) && now - lastDiag_ > std::chrono::milliseconds(250))
            {
                diagSig_ = sig; lastDiag_ = now;
                for (int q : {kLiveCnt, kSeqCnt, kPlayZero, kPlayOther, kPressCnt, kOnTick, kLastWhy, kTickDist, kOffZero, kOffOther}) notifyHostParameterChanged(q);
            }
        }
        const auto holdFor = std::chrono::milliseconds(1000 * (int)std::lround(get(kHold)));
        if (pad >= 0 && pad != ci && mayFollow) { ci = pad; switched = true; set(kCurInst, (float)(ci + 1)); set(kLastWhy, (float)(follow == 0 && !selectNote ? kWhyAlways : (why ? why : kWhyStopped))); }
        else
        {
            const int user = (int)std::lround(get(kCurInst)) - 1;
            if (user >= 0 && user < kInst && user != ci) { ci = user; switched = true; holdUntil_ = now + holdFor; set(kLastWhy, (float)kWhyCur); }
        }
        if (switched)
        {
            curInst_.store(ci);
            for (int j = 0; j < kSyncCount; ++j)
            {
                const float v = getNormalised(realIdx(j, ci));
                setNormalised(proxyIdx(j), v); lastProxy[j] = v;
            }
        }
        else
        {
            for (int j = 0; j < kSyncCount; ++j)
            {
                const float proxy = getNormalised(proxyIdx(j));
                const float real  = getNormalised(realIdx(j, ci));
                if (stateLoaded_.load(std::memory_order_acquire)) return;   // a load arrived during this pass
                if (proxy != lastProxy[j])      { setNormalised(realIdx(j, ci), proxy); lastProxy[j] = proxy; holdUntil_ = now + holdFor; }   // user turned a Q-Link on EDIT
                else if (real != lastProxy[j])  { setNormalised(proxyIdx(j), real);     lastProxy[j] = real; realChanged = true; } // changed elsewhere
            }
        }

        if ((switched || realChanged) && (mode == 1 || mode == 3))
        {
            notifyHostParameterChanged(kCurInst);
            for (int j = 0; j < kSyncCount; ++j) notifyHostParameterChanged(proxyIdx(j));
        }
        if ((switched || realChanged) && (mode == 2 || mode == 3)) displayPending = true;
        if (displayPending && now - lastDisplay > std::chrono::milliseconds(120))
        { requestDisplayUpdate(); lastDisplay = now; displayPending = false; }
        if (mode == 4 && now - lastTimer > std::chrono::milliseconds(500)) { requestDisplayUpdate(); lastTimer = now; }
    }

    // ---- page WAVE (worker thread) ------------------------------------------------------------
    // ---- page WAVE (worker thread, under stateMutex_) ------------------------------------------
    // The view is a part of the file (zoom), [v0, v1) in fractions of the file. The handles S / E / A / D are view
    // positions 0..1: when the user drags one, it is converted into Start / End / Attack / Decay of the current instrument;
    // when those change elsewhere, the handles are moved to match.
    void updateWave(std::chrono::steady_clock::time_point now)
    {
        const int ci = std::min(std::max(curInst_.load(), 0), kInst - 1);
        const Sample* sm = published_[ci].load(std::memory_order_acquire);
        const double F = sm && sm->frames > 1 ? (double)sm->frames : 1.0;
        const bool rev = get(pidx(pReverse, ci)) >= 0.5f;
        const double inc = std::pow(2.0, (double)get(pidx(pPitch, ci)) / 12.0);
        const double dir = rev ? -1.0 : 1.0;
        const double fracPerMs = 44.1 * inc / F;                               // file fraction per millisecond of output
        auto playStartOf = [&](double s, double e) { return rev ? std::max(s, e) : std::min(s, e); };   // where playing begins

        // 1. handles dragged by the user -> parameters
        bool dragged = false;
        if (!handlesFromLoad_)
        {
            const double w = v1_ - v0_;
            for (int h = 0; h < 4; ++h)
            {
                const float x = get(kHS + h);
                if (x == hLast_[h]) continue;
                hLast_[h] = x; dragged = true; lastDrag_ = now;
                const double pos = v0_ + (double)x * w;
                const double ps = playStartOf(get(pidx(pStart, ci)), get(pidx(pEnd, ci)));
                if (h == 0) setPlain(pidx(pStart, ci), (float)pos);
                else if (h == 1) setPlain(pidx(pEnd, ci), (float)pos);
                else if (h == 2) setPlain(pidx(pAttack, ci), (float)std::max(0.0, dir * (pos - ps) / fracPerMs));
                else
                {
                    const double aEnd = ps + dir * get(pidx(pAttack, ci)) * fracPerMs;
                    setPlain(pidx(pDecay, ci), (float)std::max(0.0, dir * (pos - aEnd) / fracPerMs));
                }
            }
        }

        if (waveFromLoad_)
        {
            // After a state load: take the view, the picture and the handles as they are (nothing is rewritten),
            // unless the sample itself changes (then everything is recomputed as usual).
            waveFromLoad_ = false;
            viewZoom_ = std::min(std::max((int)std::lround(get(kZoom)), 0), 5); viewOn_ = (int)std::lround(get(kZoomOn));
            viewInst_ = ci; viewSample_ = sm; waveSample_ = sm;
            float k2[15] = { (float)ci, get(pidx(pStart, ci)), get(pidx(pEnd, ci)), get(pidx(pReverse, ci)), get(pidx(pPitch, ci)),
                             get(pidx(pAttack, ci)), get(pidx(pDecay, ci)), get(pidx(pSustain, ci)), get(pidx(pRelease, ci)), get(pidx(pMode, ci)),
                             get(cidx(cAttack, ci)), get(cidx(cDecay, ci)), get(cidx(cRelease, ci)), (float)v0_, (float)v1_ };
            for (int i = 0; i < 15; ++i) waveKey_[i] = k2[i];
            for (int c = 0; c < kWCols; ++c)
            {
                shownCol_[c] = wantWave_[c] = (int)std::lround(get(kWaveCol0 + c));
                shownCol_[kWCols + c] = wantEnv_[c] = (int)std::lround(get(kEnvCol0 + c));
            }
            lastDrag_ = now;
            return;
        }

        // 2. the view: whole file at 1x, else centred on Start or End, moved only when that marker leaves it
        const int zi = std::min(std::max((int)std::lround(get(kZoom)), 0), 5);
        const int on = (int)std::lround(get(kZoomOn));
        const double nw = 1.0 / (double)(1 << zi);
        const double focus = on == 0 ? (double)get(pidx(pStart, ci)) : (double)get(pidx(pEnd, ci));
        const bool viewInputs = zi != viewZoom_ || on != viewOn_ || ci != viewInst_ || sm != viewSample_;
        const bool outside = focus < v0_ + 0.05 * nw || focus > v0_ + 0.95 * nw;
        if (viewInputs || (outside && !dragged && now - lastDrag_ > std::chrono::milliseconds(400)))
        {
            v0_ = std::min(std::max(focus - nw / 2.0, 0.0), 1.0 - nw); v1_ = v0_ + nw;
            viewZoom_ = zi; viewOn_ = on; viewInst_ = ci; viewSample_ = sm;
        }

        // 3. parameters -> handles (only when something they depend on changed, so a loaded state is left alone)
        {
            const double vw = v1_ - v0_;
            const double s2 = (double)get(pidx(pStart, ci)), e2 = (double)get(pidx(pEnd, ci));
            const double ps2 = playStartOf(s2, e2);
            const double aEnd = ps2 + dir * get(pidx(pAttack, ci)) * fracPerMs;
            const double dEnd = aEnd + dir * get(pidx(pDecay, ci)) * fracPerMs;
            const double pos[4] = { s2, e2, aEnd, dEnd };
            const float hkey[8] = { (float)ci, (float)v0_, (float)v1_, (float)s2, (float)e2, (float)aEnd, (float)dEnd, (float)F };
            bool same = true; for (int i = 0; i < 8; ++i) same = same && hkey[i] == handleKey_[i];
            if (handlesFromLoad_) { for (int i = 0; i < 8; ++i) handleKey_[i] = hkey[i]; handlesFromLoad_ = false; same = true; }
            if (!same)
            {
                for (int i = 0; i < 8; ++i) handleKey_[i] = hkey[i];
                for (int h = 0; h < 4; ++h)
                {
                    const float x = (float)std::min(1.0, std::max(0.0, (pos[h] - v0_) / vw));
                    if (std::fabs(x - hLast_[h]) > 1e-5f) { hLast_[h] = x; set(kHS + h, x); notifyHostParameterChanged(kHS + h); }
                }
            }
        }

        // 4. waveform and envelope columns
        float key[15] = { (float)ci, get(pidx(pStart, ci)), get(pidx(pEnd, ci)), get(pidx(pReverse, ci)), get(pidx(pPitch, ci)),
                          get(pidx(pAttack, ci)), get(pidx(pDecay, ci)), get(pidx(pSustain, ci)), get(pidx(pRelease, ci)), get(pidx(pMode, ci)),
                          get(cidx(cAttack, ci)), get(cidx(cDecay, ci)), get(cidx(cRelease, ci)), (float)v0_, (float)v1_ };
        bool same = sm == waveSample_;
        for (int i = 0; i < 15; ++i) same = same && key[i] == waveKey_[i];
        if (!same && now - lastWaveCalc_ > std::chrono::milliseconds(12))
        {
            lastWaveCalc_ = now; waveSample_ = sm;
            for (int i = 0; i < 15; ++i) waveKey_[i] = key[i];
            computeWave(sm, ci);
        }
        int budget = 2 * kWCols;   // everything that changed, at once
        for (int i = 0; i < 2 * kWCols && budget > 0; ++i)
        {
            const int c = (waveCursor_ + i) % (2 * kWCols);
            const int idx = c < kWCols ? kWaveCol0 + c : kEnvCol0 + (c - kWCols);
            const int want = c < kWCols ? wantWave_[c] : wantEnv_[c - kWCols];
            if (want != shownCol_[c]) { shownCol_[c] = want; set(idx, (float)want); notifyHostParameterChanged(idx); --budget; waveCursor_ = (c + 1) % (2 * kWCols); }
        }
    }

    void setPlain(int index, float plain) { set(index, std::min(param(index).max, std::max(param(index).min, plain))); }

    void computeWave(const Sample* sm, int ci)
    {
        if (!sm || sm->frames < 2) { for (int c = 0; c < kWCols; ++c) { wantWave_[c] = 0; wantEnv_[c] = 0; } return; }
        const int F = sm->frames;
        const double v0 = v0_, vw = v1_ - v0_;
        auto colMid = [&](int c) { return (v0 + ((double)c + 0.5) / kWCols * vw) * F; };   // file frame at the column centre
        if (sm != peakSample_ || v0 != peakV0_ || vw != peakW_)   // peaks of the view: only when the file or the view changes
        {
            if (sm != peakSample_)
            {
                float mx = 1e-6f;
                for (int i = 0; i < F; ++i)
                {
                    mx = std::max(mx, std::fabs(sm->l[(size_t)i]));
                    if (!sm->r.empty()) mx = std::max(mx, std::fabs(sm->r[(size_t)i]));
                }
                filePeak_ = mx;   // the loudest point of the file fills the height, at every zoom
            }
            peakSample_ = sm; peakV0_ = v0; peakW_ = vw;
            for (int c = 0; c < kWCols; ++c)
            {
                const int a = (int)((v0 + (double)c / kWCols * vw) * F), b = std::max(a + 1, (int)((v0 + (double)(c + 1) / kWCols * vw) * F));
                float pk = 0.0f;
                for (int i = std::max(0, a); i < b && i < F; ++i)
                {
                    pk = std::max(pk, std::fabs(sm->l[(size_t)i]));
                    if (!sm->r.empty()) pk = std::max(pk, std::fabs(sm->r[(size_t)i]));
                }
                peaks_[c] = pk / filePeak_;
            }
        }
        double st = std::min(std::max((double)get(pidx(pStart, ci)), 0.0), 1.0), en = std::min(std::max((double)get(pidx(pEnd, ci)), 0.0), 1.0);
        if (en < st) std::swap(st, en);
        const double a = st * F, b = en * F;
        const bool rev = get(pidx(pReverse, ci)) >= 0.5f;
        const double inc = std::pow(2.0, (double)get(pidx(pPitch, ci)) / 12.0);
        for (int c = 0; c < kWCols; ++c)
        {
            const double mid = colMid(c);
            const bool inside = mid >= a && mid < b;
            int h = (int)std::lround(std::min(1.0f, peaks_[c]) * (kWLevels - 1));
            if (peaks_[c] > 0.001f) h = std::max(h, 1);
            wantWave_[c] = (inside ? kWLevels : 0) + h;
        }
        // Envelope: the engine's own envelope over the played region (pitch changes its duration; reverse plays it from
        // the right). One Shot never releases; in Gate mode the release depends on the note length: not drawn.
        tk::Env env; env.setSampleRate(44100.0);
        env.set(get(pidx(pAttack, ci)), get(pidx(pDecay, ci)), get(pidx(pSustain, ci)), get(pidx(pRelease, ci)),
                get(cidx(cAttack, ci)), get(cidx(cDecay, ci)), get(cidx(cRelease, ci)));
        env.reset(); env.noteOn();
        const double outFrames = (b - a) / inc;
        float level = 0.0f; double t = 0.0;
        int lv[kWCols]; for (int& v : lv) v = -1;
        for (int c = 0; c < kWCols; ++c) wantEnv_[c] = 0;
        std::vector<int> order; order.reserve(kWCols);
        for (int c = 0; c < kWCols; ++c) { const double mid = colMid(c); if (mid >= a && mid < b) order.push_back(c); }
        if (rev) std::reverse(order.begin(), order.end());
        for (int c : order)
        {
            const double mid = colMid(c);
            const double target = (rev ? (b - mid) : (mid - a)) / inc;   // output frames since the note started
            const double lim = std::min(target, outFrames);
            while (t < lim) { level = env.process(); t += 1.0; }
            lv[c] = (int)std::lround(std::min(1.0f, std::max(0.0f, level)) * (kELevels - 1));
        }
        // Continuous curve: each column draws a vertical segment from its level towards half-way to each neighbour.
        for (int c = 0; c < kWCols; ++c)
        {
            if (lv[c] < 0) continue;
            int lo = lv[c], hi = lv[c];
            for (int d : {-1, 1})
            {
                const int n = c + d;
                if (n < 0 || n >= kWCols || lv[n] < 0) continue;
                const int half = (lv[c] + lv[n] + (lv[n] > lv[c] ? 1 : 0)) / 2;
                lo = std::min(lo, half); hi = std::max(hi, half);
            }
            wantEnv_[c] = 1 + hi * (hi + 1) / 2 + lo;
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
        v.active = false; v.smp = nullptr; v.env.reset(); v.stealLeft = 0;
    }

public:
    // Called by the entry wrapper (bottom of file) with the raw VST events, before the framework converts them:
    // remembers which note-ons the host flagged kVstMidiEventIsRealtime ("played live, not from a sequencer track").
    void noteRawEvents(const VstEvents* ev)
    {
        if (!ev) return;
        for (int i = 0; i < ev->numEvents; ++i)
        {
            const VstEvent* e = ev->events[i];
            if (!e || e->type != kVstMidiType) continue;
            const VstMidiEvent* m = reinterpret_cast<const VstMidiEvent*>(e);
            const uint8_t st = (uint8_t)m->midiData[0];
            if ((st & 0xF0) != 0x90 || m->midiData[2] == 0) continue;
            if (m->flags & kVstMidiEventIsRealtime)
            {
                const int c = liveCount_.load(std::memory_order_relaxed);
                if (c < kMaxLive) { live_[c].note = (uint8_t)m->midiData[1]; live_[c].offset = m->deltaFrames < 0 ? 0 : m->deltaFrames; live_[c].used = false; liveCount_.store(c + 1, std::memory_order_release); }
                liveSeen_.fetch_add(1, std::memory_order_relaxed);
            }
            else seqSeen_.fetch_add(1, std::memory_order_relaxed);
        }
    }
private:
    bool takeLive(const mpc::MidiEvent& e)
    {
        if (!e.isNoteOn()) return false;
        const int c = liveCount_.load(std::memory_order_acquire);
        for (int i = 0; i < c; ++i)
            if (!live_[i].used && live_[i].note == e.note() && std::abs(live_[i].offset - e.sampleOffset) <= 1) { live_[i].used = true; return true; }
        return false;
    }

    void handleMidi(const mpc::MidiEvent& e, bool live)
    {
        if (e.isNoteOn())
        {
            if (get(gLearn) >= 0.5f) { base_ = e.note(); set(gBase, (float)base_); set(gLearn, 0.0f); }
            const int k = e.note() - base_;
            const bool playing = playing_.load(std::memory_order_relaxed);
            const bool zero = e.sampleOffset == 0;
            // Learn how pads arrive: with the transport stopped every note comes from a pad (or a keyboard).
            if (!playing) { ++stopTotal_; if (zero) ++stopZero_; }
            else          { if (zero) ++playZero_; else ++playOther_; }
            const bool padsAtZero = stopTotal_ >= 4 && stopZero_ * 10 >= stopTotal_ * 9;
            // A sequencer note that happens to fall on a block start sits exactly on a tick of the MPC's 960 PPQN grid.
            // A pad hit lands there only by chance (about 1 time in 10 at 120 BPM): those hits are not followed.
            bool onTick = false;
            if (playing && zero && blockPpqValid_)
            {
                const double ticks = blockPpq_ * 960.0;
                const double dist = std::fabs(ticks - std::floor(ticks + 0.5));                  // in ticks
                const double tickFrames = 60.0 * blockSr_ / (blockBpm_ * 960.0);
                onTick = dist * tickFrames <= 1.0;
                if (onTick) ++onTickCnt_;
                tickDist_ = (int)std::min(9998.0, std::floor(dist * tickFrames * 10.0 + 0.5));
            }
            else if (playing && zero) tickDist_ = 9999;
            int why = 0;
            if (live) why = kWhyFlag;
            else if (playing && padsAtZero && zero && get(kPadRule) >= 0.5f)
            {
                // Safe: wait for the release. The tick test is not applied here (it rejected ~1 pad hit in 10);
                // requiring the note-off at offset 0 as well is what keeps sequencer notes out.
                if (k >= 0 && k < kInst) candidateFrames_[k] = kCandidateFrames;
            }
            else if (playing && padsAtZero && zero && !onTick) why = kWhyOfs0;
            else if (!playing) why = kWhyStopped;
            const int bits = why ? (kLiveBit | (why << 12)) : 0;
            if (k >= 0 && k < kInst) { trigger(k, e.velocity()); pendingPad_.store(k | bits, std::memory_order_release); }
            else if (k >= 24 && k < 24 + kInst && get(kSelNotes) >= 0.5f)
                pendingPad_.store((k - 24) | kLiveBit | kSelBit | (kWhySel << 12), std::memory_order_release);   // select only, silent
        }
        else if (e.status() == 0xA0 || e.status() == 0xD0)
        {
            // Pressure exists only while a pad is held: a hint that the note was played by hand.
            ++pressCnt_;
            if (!playing_.load(std::memory_order_relaxed)) ++pressStopped_;   // pads do send pressure: learnt while stopped
            if (e.status() == 0xA0 && pressStopped_ > 0)
            {
                const int k = e.note() - base_;
                if (k >= 0 && k < kInst && playing_.load(std::memory_order_relaxed))
                    pendingPad_.store(k | kLiveBit | (kWhyPress << 12), std::memory_order_release);
            }
        }
        else if (e.isNoteOff())
        {
            const int k = e.note() - base_;
            if (playing_.load(std::memory_order_relaxed)) { if (e.sampleOffset == 0) ++offZero_; else ++offOther_; }
            // A pad released by hand: its note-off also arrives at the start of a block. A note-off at another offset
            // (the sequencer releasing the same note) does NOT cancel the pending pad: it only expires after 4 s.
            if (k >= 0 && k < kInst && candidateFrames_[k] > 0 && e.sampleOffset == 0)
            {
                candidateFrames_[k] = 0;
                pendingPad_.store(k | kLiveBit | (kWhyRelease << 12), std::memory_order_release);
            }
            if (k >= 0 && k < kInst)
                for (int v = 0; v < kVoicesPerInst; ++v)
                    if (voices_[k][v].active && voices_[k][v].gate) voices_[k][v].env.noteOff();
        }
    }

    void trigger(int k, int velocity)
    {
        Sample* s = published_[k].load(std::memory_order_acquire);
        if (!s || s->frames < 4) return;
        // At most kMaxAudible voices sound; the oldest one is faded out over kStealFrames instead of being cut.
        int audible = 0, oldestAudible = -1, freeSlot = -1, oldestFading = -1;
        uint32_t oa = 0xFFFFFFFFu, of = 0xFFFFFFFFu;
        for (int v = 0; v < kVoicesPerInst; ++v)
        {
            const Voice& x = voices_[k][v];
            if (!x.active) { if (freeSlot < 0) freeSlot = v; continue; }
            if (x.stealLeft > 0) { if (x.age < of) { of = x.age; oldestFading = v; } continue; }
            ++audible; if (x.age < oa) { oa = x.age; oldestAudible = v; }
        }
        if (audible >= kMaxAudible && oldestAudible >= 0) voices_[k][oldestAudible].stealLeft = kStealFrames;
        const int slot = freeSlot >= 0 ? freeSlot : oldestFading >= 0 ? oldestFading : (oldestAudible >= 0 ? oldestAudible : 0);
        Voice& vo = voices_[k][slot];
        killVoice(vo);
        vo.stealLeft = 0;
        // Choke group: a new hit fades out (2 ms) the other instruments of the same group (open / closed hat).
        const int grp = (int)std::lround(get(xidx(xChoke, k)));
        if (grp > 0)
            for (int j = 0; j < kInst; ++j)
                if (j != k && (int)std::lround(get(xidx(xChoke, j))) == grp)
                    for (int v = 0; v < kVoicesPerInst; ++v)
                        if (voices_[j][v].active && voices_[j][v].stealLeft == 0) voices_[j][v].stealLeft = kStealFrames;

        double st = (double)get(pidx(pStart, k)), en = (double)get(pidx(pEnd, k));
        st = std::min(std::max(st, 0.0), 1.0); en = std::min(std::max(en, 0.0), 1.0);
        // Start is where playing begins: Start < End forwards; with Reverse, Start is the right-hand point (0.13).
        double a = std::min(st, en) * s->frames, b = std::max(st, en) * s->frames;
        if (b < a + 32.0) { if (a + 32.0 <= s->frames) b = a + 32.0; else { b = s->frames; a = b - 32.0; } }

        s->refs.fetch_add(1);
        vo.smp = s; vo.active = true; vo.age = ++ageCounter_;
        vo.regStart = a; vo.regEnd = b;
        vo.bus = busOk_ ? std::min(std::max((int)std::lround(get(kOutBase + k)), 0), tktbus::kBuses) : 0;
        vo.reverse = get(pidx(pReverse, k)) >= 0.5f;
        vo.gate = get(pidx(pMode, k)) >= 0.5f;
        vo.pos = vo.reverse ? b - 1.0 : a;
        vo.inc = std::pow(2.0, (double)get(pidx(pPitch, k)) / 12.0);
        const float lvl = get(pidx(pLevel, k));
        vo.gain = lvl * lvl * ((float)velocity / 127.0f);
        vo.env.set(get(pidx(pAttack, k)), get(pidx(pDecay, k)), get(pidx(pSustain, k)), get(pidx(pRelease, k)),
                   get(cidx(cAttack, k)), get(cidx(cDecay, k)), get(cidx(cRelease, k)));
        vo.env.reset(); vo.env.noteOn();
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
                float* tl = (vo.bus > 0 && busOk_) ? busL_[vo.bus - 1] : outL;
                float* tr = (vo.bus > 0 && busOk_) ? busR_[vo.bus - 1] : outR;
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
                    float steal = 1.0f;
                    if (vo.stealLeft > 0) { steal = (float)vo.stealLeft / (float)kStealFrames; if (--vo.stealLeft == 0) { killVoice(vo); break; } }
                    const float g = env * fade * vo.gain * steal;
                    const int ri = i < kMaxBlock ? i : kMaxBlock - 1;
                    float xl = sl, xr = sr;
                    if (mono_[k]) xl = xr = 0.5f * (sl + sr);
                    tl[i] += xl * g * rampL_[k][ri]; if (tr != tl) tr[i] += xr * g * rampR_[k][ri];
                    vo.pos += vo.reverse ? -vo.inc : vo.inc;
                }
            }
    }

    // ---- state ---------------------------------------------------------------------------------
    Voice voices_[kInst][kVoicesPerInst];
    uint32_t ageCounter_ = 0;
    int   base_ = 0;
    float master_ = 0.8f;
    std::atomic<int> curInst_{0}, pendingPad_{-1};
    // page WAVE (worker thread only)
    int   waveCursor_ = 0;
    int   diagLast_[9] = {0, 0, 0, 0, 0, 0, 9999, 0, 0};
    std::atomic<bool> stateLoaded_{false};
    std::mutex stateMutex_;
    const Sample* waveSample_ = reinterpret_cast<const Sample*>(1);   // forces a first computation
    const Sample* peakSample_ = nullptr;
    float waveKey_[15] = {};
    bool  lastRev_[kInst] = {};
    double v0_ = 0.0, v1_ = 1.0, peakV0_ = -1.0, peakW_ = -1.0;
    float  filePeak_ = 1.0f;
    int    viewZoom_ = -1, viewOn_ = -1, viewInst_ = -1;
    const Sample* viewSample_ = nullptr;
    float  hLast_[4] = {0.0f, 1.0f, 0.0f, 0.0f}, handleKey_[8] = {};
    bool   handlesFromLoad_ = false, waveFromLoad_ = false;
    std::chrono::steady_clock::time_point lastDrag_{};
    float peaks_[kWCols] = {};
    int   wantWave_[kWCols] = {}, wantEnv_[kWCols] = {}, shownCol_[2 * kWCols] = {};
    std::chrono::steady_clock::time_point lastWaveCalc_{};
    static constexpr int kLiveBit = 0x100, kSelBit = 0x200, kMaxLive = 64;
    enum { kWhyStopped = 1, kWhyOfs0 = 2, kWhyPress = 3, kWhySel = 4, kWhyFlag = 5, kWhyAlways = 6, kWhyCur = 7, kWhyRelease = 8 };
    static constexpr int kCandidateFrames = 4 * 44100;
    int  candidateFrames_[kInst] = {};
    uint32_t offZero_ = 0, offOther_ = 0;
    int  tickDist_ = 9999;
    uint32_t onTickCnt_ = 0, pressStopped_ = 0, diagSig_ = 0;
    std::chrono::steady_clock::time_point lastDiag_{};
    bool   blockPpqValid_ = false;
    double blockPpq_ = 0.0, blockBpm_ = 120.0, blockSr_ = 44100.0;
    uint32_t stopTotal_ = 0, stopZero_ = 0, playZero_ = 0, playOther_ = 0, pressCnt_ = 0;   // written by the audio thread, read for display
    struct LiveNote { uint8_t note; int offset; bool used; };
    LiveNote live_[kMaxLive] = {};
    std::atomic<int> liveCount_{0};
    std::atomic<uint32_t> liveSeen_{0}, seqSeen_{0};
    std::atomic<bool> playing_{false}, initialLoadDone_{false};
    tktbus::Segment* bus_ = nullptr;
    bool  busOk_ = false;
    float busL_[tktbus::kBuses][kMaxBlock] = {}, busR_[tktbus::kBuses][kMaxBlock] = {};
    float rampL_[kInst][kMaxBlock] = {}, rampR_[kInst][kMaxBlock] = {};
    float instL_[kInst] = {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}, instR_[kInst] = {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1};
    bool  mono_[kInst] = {};
    bool  snapRamps_ = true;
    float delayL_[kMaxBlock] = {}, delayR_[kMaxBlock] = {};
    int   delayN_ = 0;
    std::chrono::steady_clock::time_point holdUntil_{};   // worker thread only
    std::atomic<Sample*> published_[kInst] = {};
    std::atomic<int>     lenFrames_[kInst] = {};
    std::atomic<float>   sampleRate_{44100.0f};
    std::atomic<bool>    running_{false};
    std::thread          worker_;
    std::vector<std::pair<Sample*, std::chrono::steady_clock::time_point>> retired_;  // worker thread only
    std::string samplesDir_;
    std::vector<std::string> files_, names_;
};

#ifndef MPCTAKT_NO_ENTRY
// Entry point: the framework's own one, plus a thin wrapper around its dispatcher that shows MPCtakt the raw MIDI
// events (the framework keeps only the 3 MIDI bytes and drops the VST "realtime" flag). Everything else is forwarded.
static VstIntPtr mpctaktDispatcher(AEffect* e, VstInt32 op, VstInt32 idx, VstIntPtr val, void* ptr, float opt)
{
    if (op == effProcessEvents && e && e->object)
        static_cast<MPCtakt*>(static_cast<mpc::Plugin*>(e->object))->noteRawEvents(static_cast<const VstEvents*>(ptr));
    if ((op == effSetChunk || op == effSetProgram) && e && e->object)
    {
        MPCtakt* pl = static_cast<MPCtakt*>(static_cast<mpc::Plugin*>(e->object));
        std::lock_guard<std::mutex> lock(pl->stateMutex());
        const VstIntPtr r = mpc::detail::dispatcher(e, op, idx, val, ptr, opt);
        pl->loadExtraState(nullptr, 0);   // a program change loads values too: take them as they are
        return r;
    }
    return mpc::detail::dispatcher(e, op, idx, val, ptr, opt);
}
extern "C" MPC_EXPORT AEffect* VSTPluginMain(audioMasterCallback host)
{
    if (host != nullptr && host(nullptr, audioMasterVersion, 0, 0, nullptr, 0.0f) == 0) return nullptr;
    AEffect* e = mpc::detail::createEffect(new MPCtakt(), host);
    if (e) e->dispatcher = &mpctaktDispatcher;
    return e;
}
#if defined(__APPLE__)
extern "C" MPC_EXPORT AEffect* main_macho(audioMasterCallback host) { return VSTPluginMain(host); }
#endif
#endif
