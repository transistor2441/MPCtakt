// MPCtakt Out - plays one audio bus of the MPCtakt instrument on its own MPC track.
//
// Put MPCtakt on a plugin track, route instruments to "Bus 1..8" (pages OUT / EDIT of MPCtakt), then create one more
// plugin track per bus and load "MPCtakt Out" on it, with the same Bus number. Everything that the MPC offers on a
// track now works on that bus: insert effects, sends, Mother Ducker sidechain, volume, mute/solo, output choice.
//
// The audio travels through shared memory (common/mpctakt_bus.h). The Out plugin always plays what MPCtakt produced one
// process cycle earlier; whether this track is processed before or after the MPCtakt track is detected from timestamps
// (Order = Auto) or set by hand. Phase / Link are display-only: open the screen again to refresh them.

#include "mpc_plugin.h"
#include "../../common/mpctakt_bus.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
constexpr int kOutProto = 0, kOutBus = 1, kOutLevel = 2, kOutMute = 3, kOutOrder = 4, kOutPhase = 5, kOutLink = 6;
constexpr double kStaleNs = 250.0e6;       // the instrument has not run for 250 ms: treat as absent
}

class MPCtaktOut : public mpc::Plugin
{
public:
    MPCtaktOut() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::intParam   ("proto", "Proto",  0, 9, 1));                        // parameter 0 must be harmless (the MPC nudges it)
        addParam(mpc::intParam   ("bus",   "Bus",    1, tktbus::kBuses, 1));
        addParam(mpc::floatParam ("level", "Level",  0.0f, 1.0f, 0.8f, "", 2));
        addParam(mpc::boolParam  ("mute",  "Mute",   false));
        addParam(mpc::choiceParam("order", "Order",  {"Auto", "After", "Before"}, 0));
        { mpc::Param p = mpc::intParam("phase", "Phase", 0, 100, 0); p.automatable = false; addParam(p); }
        { mpc::Param p = mpc::intParam("link",  "Link",  0, 1, 0);   p.automatable = false; addParam(p); }
        addProgram("Default", {1, 1, 0.8f, 0, 0, 0, 0});
        seg_ = tktbus::open();
    }
    ~MPCtaktOut() override { tktbus::close(seg_); }

    void prepare(double sampleRate, int) override { sr_ = sampleRate; reset(); }
    void reset() override { gain_ = 0.0f; vote_ = 0; after_ = true; }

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
        if (!seg_ || n > kMaxN) return;

        const int64_t now = tktbus::nowNs();
        const int64_t last = seg_->h.lastStartNs.load(std::memory_order_relaxed);
        const bool alive = last != 0 && (double)(now - last) < kStaleNs;
        set(kOutLink, alive ? 1.0f : 0.0f);
        if (!alive) { gain_ = 0.0f; return; }

        // Is this track processed after the MPCtakt track in the cycle (phase near 0) or before it (phase near 1)?
        const double period = (double)n / sr_ * 1.0e9;
        const float ph = tktbus::phase(seg_, now, period);
        vote_ = std::min(32, std::max(-32, vote_ + (ph < 0.5f ? 1 : -1)));
        if (vote_ >= 16) after_ = true; else if (vote_ <= -16) after_ = false;
        const int order = (int)std::lround(get(kOutOrder));
        const bool after = order == 1 ? true : order == 2 ? false : after_;
        set(kOutPhase, std::floor(ph * 100.0f));

        const int bus = std::min(std::max((int)std::lround(get(kOutBus)), 1), tktbus::kBuses) - 1;
        const uint64_t delay = (uint64_t)n * (after ? 2u : 1u);          // always one cycle behind the instrument
        if (!tktbus::read(seg_, bus, n, delay, bl_, br_)) return;

        const float lvl = get(kOutLevel);
        const float target = get(kOutMute) >= 0.5f ? 0.0f : lvl * lvl * 1.5625f;   // 0.8 = unity
        float g = gain_;
        for (int i = 0; i < n; ++i)
        {
            g += (target - g) * 0.004f;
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
        info.version = 1000; info.isInstrument = true;
        info.numInputs = 0; info.numOutputs = 2; info.tailSamples = 0;
        return info;
    }
    static constexpr char kUid[5] = "Tzdo";
    static constexpr int kMaxN = 1024;

    tktbus::Segment* seg_ = nullptr;
    double sr_ = 44100.0;
    float  gain_ = 0.0f;
    int    vote_ = 0;
    bool   after_ = true;
    float  bl_[kMaxN] = {}, br_[kMaxN] = {};
};

#ifndef MPCTAKT_NO_ENTRY
MPC_PLUGIN_ENTRY(MPCtaktOut)
#endif
