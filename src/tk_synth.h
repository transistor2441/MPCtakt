// MPCtakt sound generator (0.39): drum, bass and tonal sounds made by synthesis, with settings drawn at random within
// ranges that depend on a style. Used on the MPC (page GEN: worker thread) and by tools/genkits (the demo kits).
// No allocation in the inner loops beyond the output buffers; no system calls.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace tk { namespace syn {

enum Type { stKeep = 0, stKick, stSnare, stClap, stHatC, stHatO, stRim, stTom, stPerc, stBassShort, stBassLong, stChord,
            stStab, stPad, stRiser, stFx, stCrash, stRide, kNumTypes };
inline const char* typeName(int t)
{
    static const char* n[kNumTypes] = {"Keep", "Kick", "Snare", "Clap", "HatC", "HatO", "Rim", "Tom", "Perc", "Bass Short",
                                       "Bass Long", "Chord", "Stab", "Pad", "Riser", "FX", "Crash", "Ride"};
    return t >= 0 && t < kNumTypes ? n[t] : "?";
}
inline const char* typeShort(int t)   // for file names
{
    static const char* n[kNumTypes] = {"Keep", "Kick", "Snare", "Clap", "HatC", "HatO", "Rim", "Tom", "Perc", "BassS",
                                       "BassL", "Chord", "Stab", "Pad", "Riser", "FX", "Crash", "Ride"};
    return t >= 0 && t < kNumTypes ? n[t] : "x";
}

enum Style { syTechno = 0, syHardtek, syTrance, syDnb, syDub, syAmbient, syHipHop, syHouse, syElectro, syIndustrial, kNumStyles };
inline const char* styleName(int s)
{
    static const char* n[kNumStyles] = {"Techno", "Hardtek", "Trance", "Drum and Bass", "Dub", "Ambient", "Hip Hop", "House",
                                        "Electro", "Industrial"};
    return s >= 0 && s < kNumStyles ? n[s] : "?";
}
// pads 1..16 for a new kit: 1-2 kick, 3-4 snare, 5-6 bass, 7 open hat, 8 closed hat, 9..16 a mix for the style
inline int defaultType(int style, int pad)
{
    static const int head[8] = {stKick, stKick, stSnare, stSnare, stBassShort, stBassLong, stHatO, stHatC};
    if (pad < 8) return head[pad];
    static const int mix[kNumStyles][8] = {
        {stClap, stRim, stPerc, stPerc, stStab, stRide, stFx, stRiser},          // techno
        {stClap, stPerc, stPerc, stStab, stFx, stFx, stRiser, stCrash},          // hardtek
        {stClap, stRide, stCrash, stChord, stPad, stRiser, stFx, stPerc},        // trance
        {stRim, stPerc, stRide, stCrash, stStab, stPad, stFx, stRiser},          // drum and bass
        {stRim, stPerc, stChord, stStab, stFx, stFx, stPad, stCrash},            // dub
        {stPerc, stPerc, stChord, stPad, stPad, stRiser, stFx, stRide},          // ambient
        {stClap, stRim, stPerc, stChord, stStab, stFx, stCrash, stPerc},         // hip hop
        {stClap, stRim, stPerc, stChord, stStab, stRide, stCrash, stFx},         // house
        {stClap, stRim, stPerc, stTom, stStab, stFx, stFx, stCrash},             // electro
        {stClap, stPerc, stPerc, stFx, stFx, stStab, stRiser, stCrash},          // industrial
    };
    return mix[std::min(std::max(style, 0), kNumStyles - 1)][pad - 8];
}

struct Rng
{
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed : 0x9e3779b9u) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }   // 0..1
    float range(float a, float b) { return a + (b - a) * uni(); }
    int pick(int n) { return (int)(next() % (uint32_t)std::max(n, 1)); }
    bool chance(float p) { return uni() < p; }
    float noise() { return uni() * 2.0f - 1.0f; }
};

constexpr double kTwoPi = 6.283185307179586;

// state-variable filter (TPT), coefficients set per sample when they move
struct Svf
{
    float ic1 = 0, ic2 = 0, g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0;
    void set(double fc, double q, double sr)
    {
        fc = std::min(std::max(fc, 10.0), sr * 0.45);
        g = (float)std::tan(3.141592653589793 * fc / sr); k = (float)(1.0 / std::max(q, 0.3));
        a1 = 1.0f / (1.0f + g * (g + k)); a2 = g * a1; a3 = g * a2;
    }
    void tick(float x, float& lo, float& bd, float& hi)
    {
        const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2 * v1 - ic1; ic2 = 2 * v2 - ic2; lo = v2; bd = v1; hi = x - k * v1 - v2;
    }
    float lp(float x) { float l, b, h; tick(x, l, b, h); return l; }
    float bp(float x) { float l, b, h; tick(x, l, b, h); return b; }
    float hp(float x) { float l, b, h; tick(x, l, b, h); return h; }
};

inline float sat(float x, float drive) { return drive <= 1.0f ? x : std::tanh(x * drive) / std::tanh(drive); }
inline double noteHz(double midi) { return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0); }

struct Sound
{
    std::vector<float> l, r;   // r empty = mono
    std::string name;          // e.g. "Kick deep", for the file name
    float level = 0.8f;        // suggested pad level
    bool gate = false;         // suggested mode (true = Gate)
};

// band-limited-ish saw (PolyBLEP)
struct Saw
{
    double ph = 0, inc = 0;
    void setHz(double hz, double sr) { inc = hz / sr; }
    float tick()
    {
        double t = ph; ph += inc; if (ph >= 1.0) ph -= 1.0;
        float v = (float)(2.0 * t - 1.0);
        if (t < inc) { const double x = t / inc; v -= (float)(x + x - x * x - 1.0); }
        else if (t > 1.0 - inc) { const double x = (t - 1.0) / inc; v -= (float)(x * x + x + x + 1.0); }
        return v;
    }
};

inline void finish(Sound& s, float peakDb = -1.0f)
{
    float pk = 1e-9f;
    for (float v : s.l) pk = std::max(pk, std::fabs(v));
    for (float v : s.r) pk = std::max(pk, std::fabs(v));
    const float g = std::pow(10.0f, peakDb / 20.0f) / pk;
    for (float& v : s.l) v *= g;
    for (float& v : s.r) v *= g;
    // 2 ms fade-out at the end (no click), trim trailing silence (below -70 dB)
    auto trim = [&](std::vector<float>& b, size_t keep) { b.resize(keep); };
    size_t last = 0;
    const float th = 0.0003f;
    for (size_t i = 0; i < s.l.size(); ++i) if (std::fabs(s.l[i]) > th || (!s.r.empty() && std::fabs(s.r[i]) > th)) last = i;
    const size_t keep = std::min(s.l.size(), last + 64);
    trim(s.l, keep); if (!s.r.empty()) trim(s.r, keep);
    const size_t f = std::min<size_t>(88, keep);
    for (size_t i = 0; i < f; ++i) { const float a = (float)i / (float)f; s.l[keep - 1 - i] *= a; if (!s.r.empty()) s.r[keep - 1 - i] *= a; }
}

// ---------------------------------------------------------------- the instruments
// root: MIDI note of the kit's key (basses and chords use it)

inline Sound kick(int st, Rng& r, double sr)
{
    Sound s;
    float fEnd = 50, fStart = 260, tauP = 0.04f, dec = 0.5f, drive = 2, click = 0.4f, tail = 0;
    switch (st)
    {
        case syTechno:     fEnd = r.range(44, 54); fStart = r.range(180, 320); tauP = r.range(0.025f, 0.055f); dec = r.range(0.35f, 0.7f); drive = r.range(1.5f, 3.5f); click = r.range(0.2f, 0.5f); tail = r.range(0, 0.3f); break;
        case syHardtek:    fEnd = r.range(48, 60); fStart = r.range(280, 520); tauP = r.range(0.02f, 0.045f); dec = r.range(0.4f, 0.8f); drive = r.range(5, 12); click = r.range(0.3f, 0.7f); tail = r.range(0.2f, 0.5f); break;
        case syTrance:     fEnd = r.range(48, 58); fStart = r.range(200, 340); tauP = r.range(0.02f, 0.04f); dec = r.range(0.3f, 0.5f); drive = r.range(1.5f, 2.8f); click = r.range(0.3f, 0.6f); break;
        case syDnb:        fEnd = r.range(50, 62); fStart = r.range(220, 400); tauP = r.range(0.015f, 0.03f); dec = r.range(0.18f, 0.35f); drive = r.range(1.5f, 3); click = r.range(0.5f, 0.9f); break;
        case syDub:        fEnd = r.range(40, 50); fStart = r.range(120, 200); tauP = r.range(0.04f, 0.08f); dec = r.range(0.5f, 0.9f); drive = r.range(1, 1.6f); click = r.range(0, 0.15f); break;
        case syAmbient:    fEnd = r.range(42, 55); fStart = r.range(110, 220); tauP = r.range(0.04f, 0.09f); dec = r.range(0.4f, 0.9f); drive = 1; click = r.range(0, 0.1f); break;
        case syHipHop:     fEnd = r.range(48, 62); fStart = r.range(150, 280); tauP = r.range(0.02f, 0.05f); dec = r.range(0.25f, 0.55f); drive = r.range(1.5f, 4); click = r.range(0.3f, 0.7f); break;
        case syHouse:      fEnd = r.range(46, 56); fStart = r.range(180, 300); tauP = r.range(0.025f, 0.045f); dec = r.range(0.3f, 0.55f); drive = r.range(1.3f, 2.5f); click = r.range(0.25f, 0.5f); break;
        case syElectro:    fEnd = r.range(42, 52); fStart = r.range(140, 260); tauP = r.range(0.03f, 0.07f); dec = r.range(0.45f, 1.0f); drive = r.range(1.2f, 2.5f); click = r.range(0.1f, 0.3f); break;
        default:           fEnd = r.range(44, 58); fStart = r.range(250, 500); tauP = r.range(0.02f, 0.05f); dec = r.range(0.3f, 0.7f); drive = r.range(6, 14); click = r.range(0.4f, 0.8f); tail = r.range(0.2f, 0.5f); break;
    }
    const int n = (int)(sr * (dec * 2.2f + 0.05f));
    s.l.resize((size_t)n);
    double ph = 0; Svf ck; ck.set(r.range(2500, 5000), 0.9, sr);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const double f = fEnd + (fStart - fEnd) * std::exp(-t / tauP);
        ph += f / sr;
        const float body = (float)std::sin(kTwoPi * ph) * (float)std::exp(-t / dec) * (float)(t < 0.002 ? t / 0.002 : 1.0);
        const float c = click * ck.bp(r.noise()) * (float)std::exp(-t / 0.004);
        float v = body + c;
        if (tail > 0) v += tail * (float)std::sin(kTwoPi * ph * 2.0) * (float)std::exp(-t / (dec * 0.4));
        s.l[(size_t)i] = sat(v, drive);
    }
    s.name = drive > 5 ? "Kick hard" : dec > 0.6f ? "Kick long" : dec < 0.3f ? "Kick tight" : "Kick";
    finish(s); s.level = 0.85f; return s;
}

inline Sound tom(int st, Rng& r, double sr)
{
    Sound s; (void)st;
    const float f0 = r.range(90, 220), dec = r.range(0.2f, 0.45f);
    const int n = (int)(sr * dec * 3);
    s.l.resize((size_t)n); double ph = 0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr, f = f0 * (1.0 + 0.6 * std::exp(-t / 0.03));
        ph += f / sr;
        s.l[(size_t)i] = sat((float)(std::sin(kTwoPi * ph) * std::exp(-t / dec)) + 0.15f * r.noise() * (float)std::exp(-t / 0.01), 1.5f);
    }
    s.name = f0 > 160 ? "Tom hi" : f0 > 120 ? "Tom mid" : "Tom lo";
    finish(s); s.level = 0.75f; return s;
}

inline Sound snare(int st, Rng& r, double sr)
{
    Sound s;
    float f1 = r.range(170, 240), tone = 0.5f, decT = 0.08f, decN = 0.18f, bpLo = 1500, bpHi = 7000, drive = 1.5f, ring = 0;
    switch (st)
    {
        case syDnb:     f1 = r.range(220, 300); tone = r.range(0.4f, 0.7f); decT = r.range(0.04f, 0.08f); decN = r.range(0.1f, 0.18f); bpLo = 2500; drive = r.range(2, 4); break;
        case syHipHop:  tone = r.range(0.3f, 0.6f); decT = r.range(0.06f, 0.12f); decN = r.range(0.18f, 0.32f); bpLo = 1200; bpHi = 6000; drive = r.range(1.5f, 3); break;
        case syDub:     tone = r.range(0.4f, 0.7f); decN = r.range(0.25f, 0.45f); ring = r.range(0.3f, 0.6f); break;
        case syAmbient: tone = r.range(0.2f, 0.4f); decN = r.range(0.25f, 0.5f); bpLo = 3000; bpHi = 9000; drive = 1; break;
        case syHardtek: case syIndustrial: tone = r.range(0.4f, 0.7f); decN = r.range(0.12f, 0.25f); drive = r.range(4, 9); break;
        case syTrance:  tone = r.range(0.3f, 0.5f); decN = r.range(0.15f, 0.3f); bpLo = 2500; bpHi = 9000; break;
        default:        tone = r.range(0.3f, 0.6f); decT = r.range(0.05f, 0.1f); decN = r.range(0.12f, 0.25f); drive = r.range(1.2f, 2.5f); break;
    }
    const int n = (int)(sr * (decN * 3.5f + 0.05f));
    s.l.resize((size_t)n);
    Svf hp, lp; hp.set(bpLo, 0.7, sr); lp.set(bpHi, 0.7, sr);
    double p1 = 0, p2 = 0; const float f2 = f1 * r.range(1.45f, 1.8f);
    std::vector<float> comb(ring > 0 ? (size_t)(sr * 0.011) : 1, 0.0f); size_t ci = 0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        p1 += f1 * (1 + 0.3 * std::exp(-t / 0.01)) / sr; p2 += f2 / sr;
        const float tn = tone * (float)((std::sin(kTwoPi * p1) + 0.5 * std::sin(kTwoPi * p2)) * std::exp(-t / decT));
        float nz = lp.lp(hp.hp(r.noise())) * (float)std::exp(-t / decN) * (float)(t < 0.001 ? t / 0.001 : 1.0);
        if (ring > 0) { const float y = nz + ring * comb[ci]; comb[ci] = y * 0.7f; ci = (ci + 1) % comb.size(); nz = y; }
        s.l[(size_t)i] = sat(tn + nz * 1.3f, drive);
    }
    s.name = ring > 0 ? "Snare ring" : drive > 4 ? "Snare dirty" : decN > 0.3f ? "Snare long" : "Snare";
    finish(s); s.level = 0.8f; return s;
}

inline Sound clap(int st, Rng& r, double sr)
{
    Sound s;
    const float dec = st == syAmbient || st == syDub ? r.range(0.3f, 0.6f) : r.range(0.15f, 0.35f);
    const int n = (int)(sr * (dec * 3.5f + 0.06f));
    s.l.resize((size_t)n);
    Svf bp; bp.set(r.range(900, 1600), r.range(1.0, 2.0), sr);
    const int bursts = 3 + r.pick(2); const float gap = r.range(0.008f, 0.014f);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        float env = 0;
        for (int b = 0; b < bursts; ++b) { const double tb = t - b * gap; if (tb >= 0) env = std::max(env, (float)std::exp(-tb / 0.006)); }
        const double tl = t - bursts * gap;
        if (tl >= 0) env = std::max(env, 0.7f * (float)std::exp(-tl / dec));
        s.l[(size_t)i] = bp.bp(r.noise()) * env * 2.0f;
    }
    s.name = dec > 0.3f ? "Clap room" : "Clap";
    finish(s); s.level = 0.75f; return s;
}

// metallic noise: six square waves (808-like ratios) through band-pass + high-pass
inline float metal(double t, double base, const double* ph)
{
    static const double ratio[6] = {1.0, 1.4823, 1.8005, 2.5455, 2.6276, 3.8968};
    float v = 0;
    for (int k = 0; k < 6; ++k) v += std::fmod(base * ratio[k] * t + ph[k], 1.0) < 0.5 ? 1.0f : -1.0f;
    return v / 6.0f;
}

inline Sound hat(int st, Rng& r, double sr, bool open)
{
    Sound s;
    const float dec = open ? (st == syAmbient ? r.range(0.5f, 1.0f) : r.range(0.22f, 0.55f)) : r.range(0.025f, 0.075f);
    const double base = r.range(260, 420);
    const float noiseMix = st == syHipHop || st == syAmbient ? r.range(0.5f, 0.9f) : r.range(0.2f, 0.6f);
    double ph[6]; for (double& p : ph) p = r.uni();
    const int n = (int)(sr * (dec * 4 + 0.02f));
    s.l.resize((size_t)n);
    Svf bp, hp; bp.set(r.range(8000, 11000), 1.2, sr); hp.set(r.range(6000, 8000), 0.7, sr);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const float m = metal(t, base, ph) * (1 - noiseMix) + r.noise() * noiseMix;
        s.l[(size_t)i] = hp.hp(bp.bp(m) * 2.0f + m * 0.3f) * (float)std::exp(-t / dec) * (float)(t < 0.0005 ? t / 0.0005 : 1.0);
    }
    s.name = open ? "Hat open" : "Hat closed";
    finish(s); s.level = open ? 0.6f : 0.65f; return s;
}

inline Sound cymbal(int st, Rng& r, double sr, bool ride)
{
    Sound s; (void)st;
    const float dec = ride ? r.range(0.7f, 1.4f) : r.range(1.4f, 2.8f);
    const double base = ride ? r.range(300, 450) : r.range(350, 520);
    double ph[6]; for (double& p : ph) p = r.uni();
    const int n = (int)(sr * dec * 3);
    s.l.resize((size_t)n); s.r.resize((size_t)n);
    Svf hpL, hpR; hpL.set(ride ? 4000 : 3000, 0.7, sr); hpR.set(ride ? 4300 : 3300, 0.7, sr);
    double bell = 0; const double bellHz = r.range(600, 900);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const float env = (float)std::exp(-t / dec) * (float)(t < 0.001 ? t / 0.001 : 1.0);
        const float m = metal(t, base, ph) * 0.5f;
        bell += bellHz / sr;
        const float b = ride ? 0.25f * (float)std::sin(kTwoPi * bell) * (float)std::exp(-t / 0.5) : 0.0f;
        s.l[(size_t)i] = hpL.hp(m + r.noise() * 0.6f) * env + b;
        s.r[(size_t)i] = hpR.hp(m + r.noise() * 0.6f) * env + b;
    }
    s.name = ride ? "Ride" : "Crash";
    finish(s); s.level = 0.55f; return s;
}

inline Sound rim(int st, Rng& r, double sr)
{
    Sound s; (void)st;
    const int n = (int)(sr * 0.12);
    s.l.resize((size_t)n);
    const double f = r.range(380, 560); double ph = 0;
    Svf bp; bp.set(r.range(1800, 3200), 2.5, sr);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr; ph += f / sr;
        s.l[(size_t)i] = (float)(std::sin(kTwoPi * ph) * std::exp(-t / 0.012)) + bp.bp(r.noise()) * 2.5f * (float)std::exp(-t / 0.008);
    }
    s.name = "Rim";
    finish(s); s.level = 0.7f; return s;
}

inline Sound perc(int st, Rng& r, double sr)
{
    Sound s;
    const int kind = r.pick(4);   // 0 FM blip, 1 cowbell, 2 wood / conga, 3 shaker
    const float dec = kind == 3 ? r.range(0.06f, 0.15f) : r.range(0.06f, st == syAmbient || st == syDub ? 0.5f : 0.28f);
    const int n = (int)(sr * (dec * 4 + 0.03f));
    s.l.resize((size_t)n);
    double pc = 0, pm = 0, p2 = 0;
    const double fc = kind == 2 ? r.range(180, 420) : r.range(300, 1400);
    const double ratio = std::vector<double>{1.0, 1.414, 2.0, 2.5, 3.5}[(size_t)r.pick(5)];
    const float index = r.range(1.0f, 6.0f);
    Svf bp; bp.set(kind == 3 ? r.range(5000, 9000) : r.range(700, 1100), kind == 3 ? 1.0 : 3.0, sr);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const float env = (float)std::exp(-t / dec);
        float v;
        if (kind == 0) { pm += fc * ratio / sr; pc += fc / sr; v = (float)std::sin(kTwoPi * pc + index * std::exp(-t / (dec * 0.5)) * std::sin(kTwoPi * pm)); }
        else if (kind == 1) { pc += 540.0 / sr; p2 += 800.0 / sr; v = bp.bp((std::fmod(pc, 1.0) < 0.5 ? 1.0f : -1.0f) + (std::fmod(p2, 1.0) < 0.5 ? 1.0f : -1.0f)) * 1.5f; }
        else if (kind == 2) { pc += fc * (1 + 0.4 * std::exp(-t / 0.008)) / sr; v = (float)std::sin(kTwoPi * pc) + 0.2f * r.noise() * (float)std::exp(-t / 0.004); }
        else { v = bp.bp(r.noise()) * 2.0f * (float)(t < 0.01 ? t / 0.01 : 1.0); }
        s.l[(size_t)i] = v * env;
    }
    static const char* nm[4] = {"Perc FM", "Cowbell", "Conga", "Shaker"};
    s.name = nm[kind];
    finish(s); s.level = 0.65f; return s;
}

inline Sound bass(int st, Rng& r, double sr, int root, bool longOne)
{
    Sound s;
    const double hz = noteHz(root - (root >= 40 ? 12 : 0));
    float dur = longOne ? r.range(1.6f, 3.2f) : r.range(0.22f, 0.45f);
    int wave = 0;   // 0 saw, 1 square, 2 sine sub, 3 reese (2 detuned saws), 4 808 (sine with glide + drive)
    float cut0 = 300, cutEnv = 2500, res = 1.2f, drive = 1.5f, glide = 0;
    switch (st)
    {
        case syDub:        wave = 2; cut0 = 400; cutEnv = 300; drive = 1.2f; if (longOne) dur = r.range(1.5f, 2.5f); break;
        case syHipHop:     wave = longOne ? 4 : r.pick(2) ? 4 : 1; drive = r.range(1.5f, 3.5f); glide = longOne ? r.range(-5, 0) : 0; cut0 = 600; cutEnv = 900; break;
        case syDnb:        wave = longOne ? 3 : r.pick(2) ? 0 : 3; cut0 = 250; cutEnv = longOne ? 1200 : 3000; res = 1.6f; drive = r.range(1.5f, 3.5f); break;
        case syHardtek: case syIndustrial: wave = r.pick(2); drive = r.range(4, 9); cut0 = 300; cutEnv = 3500; res = 2.0f; break;
        case syTrance:     wave = 0; cut0 = 250; cutEnv = 3000; res = 2.5f; break;
        case syAmbient:    wave = 2; drive = 1; cut0 = 500; cutEnv = 200; if (longOne) dur = r.range(2.5f, 4.0f); break;
        default:           wave = r.pick(2); cut0 = r.range(180, 400); cutEnv = r.range(1500, 4000); res = r.range(1.2f, 3.0f); drive = r.range(1.3f, 2.5f); break;
    }
    const int n = (int)(sr * (dur + 0.1f));
    s.l.resize((size_t)n);
    Saw a, b; Svf f; double ph = 0;
    const float decF = longOne ? r.range(0.3f, 1.2f) : r.range(0.06f, 0.2f);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const double fr = hz * std::pow(2.0, glide * std::min(1.0, t / 0.25) / 12.0);
        a.setHz(fr, sr); b.setHz(fr * 1.007, sr);
        float o;
        switch (wave)
        {
            case 0: o = a.tick(); break;
            case 1: { const float x = a.tick(); o = x > 0 ? 0.8f : -0.8f; break; }
            case 3: o = 0.6f * (a.tick() + b.tick()); break;
            default: ph += fr / sr; o = (float)std::sin(kTwoPi * ph) + (wave == 2 ? 0.08f * (float)std::sin(2 * kTwoPi * ph) : 0.0f); break;
        }
        float v = o;
        if (wave != 2 && wave != 4)
        {
            if ((i & 15) == 0) f.set(cut0 + cutEnv * std::exp(-t / decF) + (wave == 3 ? 150 * std::sin(kTwoPi * 0.4 * t) : 0), res, sr);
            v = f.lp(o);
        }
        const float att = (float)std::min(1.0, t / (st == syAmbient ? 0.05 : 0.003));
        const float rel = (float)std::min(1.0, std::max(0.0, (dur - t) / 0.05));
        const float body = longOne ? 1.0f : (float)std::exp(-t / (dur * 0.6));
        s.l[(size_t)i] = sat(v * att * rel * body, drive);
    }
    static const char* nm[5] = {"Bass saw", "Bass square", "Bass sub", "Bass reese", "Bass 808"};
    s.name = std::string(nm[wave]) + (longOne ? " long" : "");
    finish(s); s.level = 0.8f; return s;
}

// chord tones above root for a style
inline std::vector<int> chordOf(int st, Rng& r)
{
    static const std::vector<std::vector<int>> minor = {{0, 3, 7, 10}, {0, 3, 7, 14}, {0, 7, 10, 15}, {0, 3, 10, 14}};
    static const std::vector<std::vector<int>> open = {{0, 7, 12, 17}, {0, 5, 7, 12}, {0, 7, 14, 19}};
    static const std::vector<std::vector<int>> jazz = {{0, 3, 7, 10, 14}, {0, 4, 7, 11, 14}, {0, 3, 10, 14, 17}};
    if (st == syAmbient || st == syTrance) return open[(size_t)r.pick((int)open.size())];
    if (st == syHipHop || st == syHouse) return jazz[(size_t)r.pick((int)jazz.size())];
    return minor[(size_t)r.pick((int)minor.size())];
}

// chord (keys / pluck), stab (short, filter snap) or pad (slow, long): detuned saws, stereo
inline Sound tonal(int st, Rng& r, double sr, int root, int kind)   // kind 0 chord, 1 stab, 2 pad
{
    Sound s;
    const std::vector<int> ch = chordOf(st, r);
    const double base = noteHz(root + 12 + (kind == 2 ? 0 : r.pick(2) * 12));
    const float dur = kind == 1 ? r.range(0.18f, 0.4f) : kind == 2 ? r.range(2.5f, 4.0f) : r.range(0.6f, 1.4f);
    const float att = kind == 2 ? r.range(0.3f, 0.9f) : 0.003f;
    const int voices = kind == 2 ? 3 : 2;
    const float det = kind == 2 ? 0.012f : r.range(0.003f, 0.009f);
    const int n = (int)(sr * (dur + (kind == 2 ? 0.8f : 0.15f)));
    s.l.resize((size_t)n); s.r.resize((size_t)n);
    std::vector<Saw> oscL, oscR;
    for (size_t k = 0; k < ch.size(); ++k)
        for (int v = 0; v < voices; ++v)
        {
            Saw a; a.ph = r.uni(); a.setHz(base * std::pow(2.0, ch[k] / 12.0) * (1.0 + det * (v - (voices - 1) * 0.5)), sr); oscL.push_back(a);
            Saw b; b.ph = r.uni(); b.setHz(base * std::pow(2.0, ch[k] / 12.0) * (1.0 - det * (v - (voices - 1) * 0.5)), sr); oscR.push_back(b);
        }
    Svf fl, fr;
    const float cut0 = kind == 1 ? r.range(300, 700) : kind == 2 ? r.range(900, 2500) : r.range(700, 1800);
    const float cutEnv = kind == 1 ? r.range(3000, 7000) : kind == 2 ? 0 : r.range(800, 2500);
    const float decF = kind == 1 ? r.range(0.05f, 0.15f) : 0.3f;
    const float res = kind == 1 ? r.range(1.5f, 3.5f) : 0.9f;
    const float drive = st == syHardtek || st == syIndustrial ? r.range(2, 5) : 1.2f;
    const bool echo = st == syDub && kind != 2;
    std::vector<float> dl(echo ? (size_t)(sr * 0.375) : 1, 0.0f), dr(dl.size(), 0.0f); size_t di = 0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        float a = 0, b = 0;
        for (auto& o : oscL) a += o.tick();
        for (auto& o : oscR) b += o.tick();
        a /= (float)oscL.size(); b /= (float)oscR.size();
        if ((i & 15) == 0)
        {
            const double c = cut0 + cutEnv * std::exp(-t / decF) + (kind == 2 ? 400 * std::sin(kTwoPi * 0.15 * t) : 0);
            fl.set(c, res, sr); fr.set(c * 1.02, res, sr);
        }
        const float env = (float)std::min(1.0, t / att) * (float)std::min(1.0, std::max(0.0, (dur - t) / (kind == 2 ? 0.8 : 0.08))) *
                          (kind == 0 ? (float)std::exp(-t / (dur * 0.7)) : 1.0f);
        float l = sat(fl.lp(a) * env * 2.0f, drive), rr = sat(fr.lp(b) * env * 2.0f, drive);
        if (echo) { const float el = dl[di], er = dr[di]; dl[di] = l + er * 0.45f; dr[di] = rr + el * 0.45f; di = (di + 1) % dl.size(); l += 0.5f * el; rr += 0.5f * er; }
        s.l[(size_t)i] = l; s.r[(size_t)i] = rr;
    }
    static const char* nm[3] = {"Chord", "Stab", "Pad"};
    s.name = std::string(nm[kind]) + (echo ? " dub" : "");
    finish(s, kind == 2 ? -3.0f : -1.0f); s.level = kind == 2 ? 0.6f : 0.7f; s.gate = false; return s;
}

inline Sound riser(int st, Rng& r, double sr)
{
    Sound s; (void)st;
    const float dur = r.range(1.5f, 4.0f);
    const int n = (int)(sr * (dur + 0.05f));
    s.l.resize((size_t)n); s.r.resize((size_t)n);
    Svf fl, fr; Saw a; const bool tone = r.chance(0.5f); const double f0 = r.range(80, 200), f1 = f0 * r.range(4, 16);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr, u = std::min(1.0, t / dur);
        if ((i & 15) == 0) { const double c = 200 * std::pow(60.0, u); fl.set(c, 2.5, sr); fr.set(c * 1.05, 2.5, sr); }
        float src = r.noise();
        if (tone) { a.setHz(f0 * std::pow(f1 / f0, u), sr); src = 0.5f * src + 0.7f * a.tick(); }
        const float env = (float)(u * u) * (float)std::min(1.0, std::max(0.0, (dur + 0.05 - t) / 0.05));
        s.l[(size_t)i] = fl.bp(src) * env * 2.0f; s.r[(size_t)i] = fr.bp(r.noise() * (tone ? 0.5f : 1.0f) + (tone ? 0.7f * a.tick() : 0.0f)) * env * 2.0f;
    }
    s.name = tone ? "Riser tone" : "Riser noise";
    finish(s, -2.0f); s.level = 0.6f; return s;
}

inline Sound fx(int st, Rng& r, double sr)
{
    Sound s;
    int kind = r.pick(5);   // 0 zap, 1 downlifter, 2 impact, 3 siren (dub), 4 laser
    if (st == syDub && r.chance(0.6f)) kind = 3;
    const float dur = kind == 0 ? r.range(0.12f, 0.35f) : kind == 4 ? r.range(0.25f, 0.6f) : kind == 3 ? r.range(1.5f, 3.0f) : r.range(1.0f, 2.5f);
    const int n = (int)(sr * (dur + 0.05f));
    s.l.resize((size_t)n); s.r.resize((size_t)n);
    double ph = 0; Svf f; Saw a;
    const double fa = r.range(800, 3000), fb = r.range(40, 120), lfo = r.range(2, 6);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr, u = std::min(1.0, t / dur);
        float v;
        switch (kind)
        {
            case 0: ph += (fb + (fa - fb) * std::exp(-t / 0.03)) / sr; v = (float)std::sin(kTwoPi * ph) * (float)(1 - u); break;
            case 1: if ((i & 15) == 0) f.set(8000 * std::pow(0.02, u), 1.5, sr); v = f.bp(r.noise()) * 2.0f * (float)(1 - u); break;
            case 2: ph += (fb * 0.6 + 120 * std::exp(-t / 0.08)) / sr; v = (float)std::sin(kTwoPi * ph) * (float)std::exp(-t / 0.6) + r.noise() * 0.6f * (float)std::exp(-t / 0.15); break;
            case 3: a.setHz(fa * 0.4 * std::pow(2.0, 0.5 * std::sin(kTwoPi * lfo * t)), sr); v = a.tick() * 0.6f * (float)std::min(1.0, (dur - t) / 0.3); break;
            default: ph += (fa * std::pow(0.05, u)) / sr; v = (std::fmod(ph, 1.0) < 0.5 ? 0.6f : -0.6f) * (float)(1 - u); break;
        }
        s.l[(size_t)i] = v; s.r[(size_t)i] = v;
    }
    if (kind == 3 || st == syDub)   // a little echo (stereo ping-pong)
    {
        const size_t d = (size_t)(sr * r.range(0.25f, 0.45f));
        for (size_t i = d; i < s.l.size(); ++i) { s.l[i] += 0.45f * s.r[i - d]; s.r[i] += 0.45f * s.l[i - d]; }
    }
    static const char* nm[5] = {"FX zap", "FX down", "FX impact", "FX siren", "FX laser"};
    s.name = nm[kind];
    finish(s, -2.0f); s.level = 0.6f; return s;
}

// one sound of type t for a style; root = MIDI note of the kit's key
inline Sound render(int t, int style, uint32_t seed, double sr, int root)
{
    Rng r(seed * 2654435761u + (uint32_t)t * 40503u + (uint32_t)style * 97u + 1u);
    for (int i = 0; i < 4; ++i) r.next();
    switch (t)
    {
        case stKick: return kick(style, r, sr);
        case stSnare: return snare(style, r, sr);
        case stClap: return clap(style, r, sr);
        case stHatC: return hat(style, r, sr, false);
        case stHatO: return hat(style, r, sr, true);
        case stRim: return rim(style, r, sr);
        case stTom: return tom(style, r, sr);
        case stPerc: return perc(style, r, sr);
        case stBassShort: return bass(style, r, sr, root, false);
        case stBassLong: return bass(style, r, sr, root, true);
        case stChord: return tonal(style, r, sr, root, 0);
        case stStab: return tonal(style, r, sr, root, 1);
        case stPad: return tonal(style, r, sr, root, 2);
        case stRiser: return riser(style, r, sr);
        case stFx: return fx(style, r, sr);
        case stCrash: return cymbal(style, r, sr, false);
        case stRide: return cymbal(style, r, sr, true);
        default: return Sound();
    }
}

// a key for a kit (MIDI note of the bass root, E1..D#2 range) and a usual tempo for the style
inline int rootFor(uint32_t seed) { Rng r(seed ^ 0x51ed27u); r.next(); return 28 + r.pick(12); }
inline const char* keyName(int root)
{
    static const char* n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return n[((root % 12) + 12) % 12];
}

// 16-bit PCM WAV (mono or stereo)
inline bool writeWav(const std::string& path, const Sound& s, int sr)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const int ch = s.r.empty() ? 1 : 2;
    const uint32_t frames = (uint32_t)s.l.size(), data = frames * (uint32_t)ch * 2u;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16((uint16_t)ch); u32((uint32_t)sr); u32((uint32_t)sr * (uint32_t)ch * 2u); u16((uint16_t)(ch * 2)); u16(16);
    std::fwrite("data", 1, 4, f); u32(data);
    std::vector<int16_t> buf; buf.reserve((size_t)frames * (size_t)ch);
    uint32_t d = 0x1234567u;
    for (uint32_t i = 0; i < frames; ++i)
        for (int c = 0; c < ch; ++c)
        {
            d = d * 1664525u + 1013904223u;
            const float tpdf = ((float)(d >> 16) / 65536.0f - 0.5f) / 32768.0f;
            const float v = std::min(1.0f, std::max(-1.0f, (c ? s.r[i] : s.l[i]) + tpdf));
            buf.push_back((int16_t)std::lround(v * 32767.0f));
        }
    const bool ok = std::fwrite(buf.data(), 2, buf.size(), f) == buf.size();
    std::fclose(f);
    return ok;
}

}} // namespace tk::syn
