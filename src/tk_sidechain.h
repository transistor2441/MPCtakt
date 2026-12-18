// MPCtakt sidechain (0.38): a curve started by a pad, after transistor2441's MIDIsidechain (same curves, Tension,
// Attack, Hold, Length, Depth, Vel Sens, One Shot / Held). MPCtakt uses its amount (0 = rest, 1 = fully ducked) three
// ways: as a MIDI CC (Min..Max) on the port "MPCtakt Midi Out", to duck pads, and to duck the effect returns.
// Audio thread only.
#pragma once

#include <algorithm>
#include <cmath>

namespace tk {

enum ScCurve { scLinear = 0, scExp, scLog, scSCurve, scSine, scGate, kNumScCurves };

// The release: 1 (fully ducked) at u = 0 to 0 (rest) at u = 1. Tension warps time: exponent 1/8 .. 8 over -100 .. +100.
inline float scRelease(int curve, float u, float tension)
{
    u = std::min(std::max(u, 0.0f), 1.0f);
    if (curve == scGate) return u < 1.0f ? 1.0f : 0.0f;
    if (tension != 0.0f) u = std::pow(u, std::exp2(tension * 0.03f));
    switch (curve)
    {
        case scExp:    { const float k = 5.0f, e = std::exp(-k); return (std::exp(-k * u) - e) / (1.0f - e); }
        case scLog:    { const float k = 5.0f; return 1.0f - (std::exp(k * u) - 1.0f) / (std::exp(k) - 1.0f); }
        case scSCurve: return 1.0f - u * u * (3.0f - 2.0f * u);
        case scSine:   return std::cos(u * 1.57079632679f);
        default:       return 1.0f - u;
    }
}

struct ScSettings
{
    int curve = scExp; float tension = 0.0f;
    int attack = 88, hold = 0, total = 11025;   // samples
    bool held = false;
    float depth = 1.0f, velSens = 0.0f;
};

class Sidechain
{
public:
    void trigger(const ScSettings& s, int velocity)
    {
        set_ = s;
        velAmt_ = 1.0f - s.velSens * (1.0f - (float)std::min(std::max(velocity, 1), 127) / 127.0f);
        attackLen_ = std::max(0, s.attack);
        holdLen_ = s.held ? 0 : std::max(0, s.hold);
        relLen_ = s.held ? std::max(1, s.total) : std::max(1, s.total - attackLen_ - holdLen_);
        attackFrom_ = d_;
        heldNow_ = s.held;
        t_ = 0;
        stage_ = attackLen_ > 0 ? Attack : (s.held ? Sustain : (holdLen_ > 0 ? Hold : Release));
        if (stage_ != Attack) d_ = 1.0f;
        relFrom_ = 1.0f;
    }
    void release()
    {
        if (!heldNow_) return;
        heldNow_ = false;
        if (stage_ == Attack || stage_ == Sustain) { relFrom_ = d_; stage_ = Release; t_ = 0; }
    }
    void advance(int len)
    {
        t_ += len;
        for (;;)
        {
            switch (stage_)
            {
                case Idle: d_ = 0.0f; return;
                case Attack:
                    if (t_ < attackLen_) { d_ = attackFrom_ + (1.0f - attackFrom_) * (float)t_ / (float)attackLen_; return; }
                    t_ -= attackLen_; d_ = 1.0f; relFrom_ = 1.0f;
                    stage_ = heldNow_ ? Sustain : (holdLen_ > 0 ? Hold : Release);
                    continue;
                case Sustain: d_ = 1.0f; t_ = 0; return;
                case Hold:
                    if (t_ < holdLen_) { d_ = 1.0f; return; }
                    t_ -= holdLen_; stage_ = Release; relFrom_ = 1.0f;
                    continue;
                case Release:
                    if (t_ < relLen_) { d_ = relFrom_ * scRelease(set_.curve, (float)t_ / (float)relLen_, set_.tension); return; }
                    stage_ = Idle; d_ = 0.0f; t_ = 0;
                    return;
            }
        }
    }
    bool idle() const { return stage_ == Idle; }
    // 0 = rest .. 1 = fully ducked, with Depth and the velocity
    float amount() const { return stage_ == Idle ? 0.0f : d_ * set_.depth * velAmt_; }
    void reset() { stage_ = Idle; d_ = 0.0f; t_ = 0; }

private:
    enum Stage { Idle, Attack, Sustain, Hold, Release };
    ScSettings set_;
    Stage stage_ = Idle;
    int t_ = 0, attackLen_ = 0, holdLen_ = 0, relLen_ = 1;
    float d_ = 0.0f, attackFrom_ = 0.0f, relFrom_ = 1.0f, velAmt_ = 1.0f;
    bool heldNow_ = false;
};

// Curve value at tSec after a full-velocity trigger (for the graph): same maths as Sidechain.
inline float scCurveAt(const ScSettings& s, double tSec, double sr)
{
    const double att = s.attack / sr, hold = (s.held ? 0 : s.hold) / sr;
    const double rel = std::max(1.0, (double)(s.held ? s.total : s.total - s.attack - (s.held ? 0 : s.hold))) / sr;
    float d;
    if (tSec < 0.0) d = 0.0f;
    else if (tSec < att) d = (float)(tSec / att);
    else if (tSec < att + hold) d = 1.0f;
    else if (tSec < att + hold + rel) d = scRelease(s.curve, (float)((tSec - att - hold) / rel), s.tension);
    else d = 0.0f;
    return d * s.depth;
}

} // namespace tk
