// MPCtakt Out - plays one audio bus of the MPCtakt instrument on its own MPC track.
//
// Put MPCtakt on a plugin track, route instruments to "Bus 1..16" (pages OUT / EDIT of MPCtakt), then create one more
// plugin track per bus and load "MPCtakt Out" on it, with the same Bus number. Everything that the MPC offers on a
// track now works on that bus: insert effects, sends, Mother Ducker (sidechain), volume, output.
// Note: the MPC's track mute must be in "Audio" mode for these tracks (they receive no MIDI events, so "Event" mute
// has nothing to mute). The Mute switch of this plugin works in both cases.
//
// Timing (common/mpctakt_bus.h): this plugin plays the block that MPCtakt produced in the previous process cycle,
// whatever the order in which the MPC processes the tracks. It keeps its own read position (+1 block per call) and
// only re-anchors, with a crossfade, when that position becomes unsafe or is off for several blocks in a row.

#include "mpc_plugin.h"
#include "../../common/mpctakt_bus.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
enum { kOutProto = 0, kOutBus, kOutLevel, kOutMute, kOutOrder, kOutPhase, kOutLink, kOutResync };
constexpr double kStaleNs  = 250.0e6;   // the instrument has not run for 250 ms: treat as absent
constexpr int    kOffLimit = 4;         // blocks in a row with a wrong position before re-anchoring
}

class MPCtaktOut : public mpc::Plugin
{
public:
    MPCtaktOut() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::intParam   ("proto", "Proto",  0, 9, 1));                        // parameter 0 must be harmless (the MPC nudges it)
        { std::vector<std::string> b; for (int i = 1; i <= tktbus::kPadBuses; ++i) b.push_back("Bus " + std::to_string(i)); for (int i = 1; i <= tktbus::kSends; ++i) b.push_back("Send " + std::to_string(i));
          addParam(mpc::choiceParam("bus", "Bus", b, 0)); }
        addParam(mpc::floatParam ("level", "Level",  0.0f, 1.0f, 0.8f, "", 2));
        addParam(mpc::boolParam  ("mute",  "Mute",   false));
        addParam(mpc::choiceParam("order", "Order",  {"Auto", "After", "Before"}, 0));
        { mpc::Param p = mpc::intParam("phase",  "Phase",  0, 200, 0); p.automatable = false; addParam(p); }
        { mpc::Param p = mpc::intParam("link",   "Link",   0, 1, 0);   p.automatable = false; addParam(p); }
        { mpc::Param p = mpc::intParam("resync", "Resyncs", 0, 9999, 0); p.automatable = false; addParam(p); }
        addProgram("Default", {1, 0, 0.8f, 0, 0, 0, 0, 0});
        seg_ = tktbus::open();
    }
    ~MPCtaktOut() override { tktbus::close(seg_); }

    void prepare(double sampleRate, int) override { sr_ = sampleRate; reset(); }
    void reset() override { gain_ = 0.0f; anchored_ = false; off_ = 0; }

    bool formatValue(int index, float plain, std::string& out) override
    {
        char b[24];
        if (index == kOutPhase) { std::snprintf(b, sizeof b, "%d%%", (int)std::lround(plain)); out = b; return true; }
        if (index == kOutLink)  { out = plain >= 0.5f ? "OK" : "No main"; return true; }
        return false;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        float* l = ctx.outputs[0];
        float* r = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        for (int i = 0; i < n; ++i) { l[i] = 0.0f; if (r != l) r[i] = 0.0f; }
        if (!seg_ || n <= 0 || n > kMaxN) return;

        const int64_t now  = tktbus::nowNs();
        const int64_t last = seg_->h.lastStartNs.load(std::memory_order_acquire);
        const bool alive = last != 0 && (double)(now - last) < kStaleNs;
        set(kOutLink, alive ? 1.0f : 0.0f);
        if (!alive) { gain_ = 0.0f; anchored_ = false; return; }

        // Has MPCtakt already started its block of THIS cycle? (it started less than half a period ago)
        const double period = (double)n / sr_ * 1.0e9;
        const double dt = (double)(now - last);
        const int order = (int)std::lround(get(kOutOrder));
        const bool begun = order == 1 ? true : order == 2 ? false : dt < 0.5 * period;
        set(kOutPhase, (float)std::min(200.0, std::floor(dt / period * 100.0)));

        const uint64_t curStart  = seg_->h.curStart.load(std::memory_order_relaxed);
        const uint64_t committed = seg_->h.writePos.load(std::memory_order_acquire);
        const uint64_t cycleStart = begun ? curStart : committed;   // first frame MPCtakt writes in this cycle
        if (cycleStart < (uint64_t)n) return;
        const uint64_t target = cycleStart - (uint64_t)n;           // = the block of the previous cycle

        bool jump = false;
        uint64_t from = rp_;
        if (!anchored_ || n != lastN_) { rp_ = target; anchored_ = true; off_ = 0; }
        else
        {
            const bool unsafe = rp_ + (uint64_t)n > committed || committed - rp_ > (uint64_t)(tktbus::kCapacity / 2);
            off_ = (rp_ == target) ? 0 : off_ + 1;
            if (unsafe || off_ >= kOffLimit)
            {
                jump = true; from = rp_; rp_ = target; off_ = 0;
                if (from + (uint64_t)n > committed) jump = false;     // old position not readable: no crossfade possible
                set(kOutResync, (float)(++resyncs_ % 10000));
            }
        }
        lastN_ = n;
        if (rp_ + (uint64_t)n > committed) { anchored_ = false; return; }   // nothing safe to play yet

        const int bus = std::min(std::max((int)std::lround(get(kOutBus)), 0), tktbus::kBuses - 1);
        tktbus::readAt(seg_, bus, rp_, n, bl_, br_);
        if (jump)
        {
            tktbus::readAt(seg_, bus, from, n, xl_, xr_);
            for (int i = 0; i < n; ++i)
            {
                const float t = (float)(i + 1) / (float)n;
                bl_[i] = bl_[i] * t + xl_[i] * (1.0f - t);
                br_[i] = br_[i] * t + xr_[i] * (1.0f - t);
            }
        }
        rp_ += (uint64_t)n;

        const float lvl = get(kOutLevel);
        const float target_g = get(kOutMute) >= 0.5f ? 0.0f : lvl * lvl * 1.5625f;   // 0.8 = unity
        float g = gain_;
        for (int i = 0; i < n; ++i)
        {
            g += (target_g - g) * 0.004f;
            l[i] = bl_[i] * g; if (r != l) r[i] = br_[i] * g;
        }
        gain_ = g;
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name = "MPCtakt Out"; info.vendor = "transistor2441";
        info.uniqueId = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version = 3000; info.isInstrument = true;
        info.numInputs = 0; info.numOutputs = 2; info.tailSamples = 0;
        return info;
    }
    static constexpr char kUid[5] = "Tzdo";
    static constexpr int kMaxN = 1024;

    tktbus::Segment* seg_ = nullptr;
    double   sr_ = 44100.0;
    float    gain_ = 0.0f;
    bool     anchored_ = false;
    uint64_t rp_ = 0;
    int      lastN_ = 0, off_ = 0;
    uint32_t resyncs_ = 0;
    float    bl_[kMaxN] = {}, br_[kMaxN] = {}, xl_[kMaxN] = {}, xr_[kMaxN] = {};
};

#ifndef MPCTAKT_NO_ENTRY
MPC_PLUGIN_ENTRY(MPCtaktOut)
#endif
