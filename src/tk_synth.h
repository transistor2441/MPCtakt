// MPCtakt sound generator. 0.39: first version. 0.40: rebuilt for much wider variation and real style identity:
//  * every type has several archetypes (a kick can be a 909, an 808 boom, a gabber, a dusty boom-bap ...), picked with
//    weights that depend on the style, each with wide ranges of its own;
//  * sounds are built from layers (click / body / sub / tok for a kick; body / noise / wires / snap for a snare ...)
//    then go through a processing chain (drive of 6 kinds, EQ, filters, bit crush, compression, room / plate / spring
//    reverb, echo) whose amounts come from the style's character (grit, lo-fi, space, brightness, length);
//  * a rumble generator (after Forge-like tools): kicks on every beat into a long reverb or a delay, low-passed,
//    distorted and ducked by the kick, rendered as a seamless loop of 1, 2 or 4 beats at the tempo.
// Used on the MPC (page GEN, worker thread) and by tools/genkits (the kits). No system calls except writeWav.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace tk { namespace syn {

enum Type { stKeep = 0, stKick, stSnare, stClap, stHatC, stHatO, stRim, stTom, stPerc, stBassShort, stBassLong, stChord,
            stStab, stPad, stRiser, stFx, stCrash, stRide, stRumble,
            st808, stShaker, stLead, stVocal, stBreak,   // 0.54: from MPCbeatGen's types (Vocal, Break Loop: from the library only)
            kNumTypes };
// 0.54: the types the generator cannot make: GENERATE takes them from the library (as RANDOM)
inline bool libraryOnly(int t) { return t == stVocal || t == stBreak; }
inline const char* typeName(int t)
{
    static const char* n[kNumTypes] = {"Keep", "Kick", "Snare", "Clap", "HatC", "HatO", "Rim", "Tom", "Perc", "Bass Short",
                                       "Bass Long", "Chord", "Stab", "Pad", "Riser", "FX", "Crash", "Ride", "Rumble",
                                       "808", "Shaker", "Lead", "Vocal", "Break Loop"};
    return t >= 0 && t < kNumTypes ? n[t] : "?";
}
inline const char* typeShort(int t)   // for file names
{
    static const char* n[kNumTypes] = {"Keep", "Kick", "Snare", "Clap", "HatC", "HatO", "Rim", "Tom", "Perc", "BassS",
                                       "BassL", "Chord", "Stab", "Pad", "Riser", "FX", "Crash", "Ride", "Rumble",
                                       "808", "Shaker", "Lead", "Vocal", "Break"};
    return t >= 0 && t < kNumTypes ? n[t] : "x";
}

enum Style { syTechno = 0, syHardtek, syTrance, syDnb, syDub, syAmbient, syHipHop, syHouse, syElectro, syIndustrial, kNumStyles };
inline const char* styleName(int s)
{
    static const char* n[kNumStyles] = {"Techno", "Hardtek", "Trance", "Drum and Bass", "Dub", "Ambient", "Hip Hop", "House",
                                        "Electro", "Industrial"};
    return s >= 0 && s < kNumStyles ? n[s] : "?";
}
inline int clampStyle(int s) { return std::min(std::max(s, 0), kNumStyles - 1); }
// the usual tempo of a style (rumble loops, echoes) when the host gives none
inline double styleBpm(int s)
{
    static const double b[kNumStyles] = {130, 175, 138, 174, 120, 90, 90, 124, 128, 135};
    return b[clampStyle(s)];
}
// pads 1..16 for a new kit: 1-2 kick, 3-4 snare, 5 short bass, 6 long bass, 7 open hat, 8 closed hat, 9..16 a mix for the style
inline int defaultType(int style, int pad)
{
    static const int head[8] = {stKick, stKick, stSnare, stSnare, stBassShort, stBassLong, stHatO, stHatC};
    if (pad < 8) return head[pad];
    static const int mix[kNumStyles][8] = {
        {stClap, stRumble, stPerc, stHatC, stStab, stRide, stFx, stRiser},     // techno
        {stRumble, stClap, stPerc, stStab, stFx, stFx, stRiser, stCrash},      // hardtek
        {stClap, stRide, stCrash, stChord, stPad, stRiser, stFx, stStab},      // trance
        {stRim, stPerc, stRide, stCrash, stStab, stPad, stFx, stRiser},        // drum and bass
        {stRim, stPerc, stChord, stStab, stFx, stFx, stPad, stRumble},         // dub
        {stPerc, stPerc, stChord, stPad, stPad, stRiser, stFx, stRide},        // ambient
        {stClap, stRim, stPerc, stChord, stStab, stFx, stCrash, stPerc},       // hip hop
        {stClap, stRim, stPerc, stChord, stStab, stRide, stCrash, stFx},       // house
        {stClap, stRim, stPerc, stTom, stStab, stFx, stFx, stCrash},           // electro
        {stRumble, stClap, stPerc, stPerc, stFx, stFx, stStab, stRiser},       // industrial
    };
    return mix[clampStyle(style)][pad - 8];
}

// ---------------------------------------------------------------- tools
struct Rng
{
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed : 0x9e3779b9u) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }   // 0..1
    float range(float a, float b) { return a + (b - a) * uni(); }
    float logr(float a, float b) { return a * std::pow(b / a, uni()); }   // log-uniform (frequencies, times)
    int pick(int n) { return (int)(next() % (uint32_t)std::max(n, 1)); }
    bool chance(float p) { return uni() < p; }
    float noise() { return uni() * 2.0f - 1.0f; }
    // index drawn with the given weights (need not sum to 1)
    int weighted(const float* w, int n)
    {
        float sum = 0; for (int i = 0; i < n; ++i) sum += std::max(0.0f, w[i]);
        float x = uni() * sum;
        for (int i = 0; i < n; ++i) { x -= std::max(0.0f, w[i]); if (x <= 0) return i; }
        return n - 1;
    }
};

constexpr double kPi = 3.141592653589793;
constexpr double kTwoPi = 6.283185307179586;
inline double noteHz(double midi) { return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
inline float clamp01(float x) { return std::min(1.0f, std::max(0.0f, x)); }

// state-variable filter (TPT)
struct Svf
{
    float ic1 = 0, ic2 = 0, g = 0, k = 1, a1 = 0, a2 = 0, a3 = 0;
    void set(double fc, double q, double sr)
    {
        fc = std::min(std::max(fc, 10.0), sr * 0.45);
        g = (float)std::tan(kPi * fc / sr); k = (float)(1.0 / std::max(q, 0.3));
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

// coloured noise: white, pink (Paul Kellet's filter), brown (integrated, leaky)
struct Noise
{
    float b0 = 0, b1 = 0, b2 = 0, br = 0;
    float tick(Rng& r, int colour)
    {
        const float w = r.noise();
        if (colour == 1) { b0 = 0.99765f * b0 + w * 0.0990460f; b1 = 0.96300f * b1 + w * 0.2965164f; b2 = 0.57000f * b2 + w * 1.0526913f; return (b0 + b1 + b2 + w * 0.1848f) * 0.25f; }
        if (colour == 2) { br = 0.985f * br + w * 0.15f; return br * 2.2f; }
        return w;
    }
};

// RBJ biquad (EQ bands)
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void norm(double c0, double c1, double c2, double d0, double d1, double d2) { b0 = c0 / d0; b1 = c1 / d0; b2 = c2 / d0; a1 = d1 / d0; a2 = d2 / d0; }
    void peak(double f, double q, double db, double sr)
    {
        const double A = std::pow(10.0, db / 40.0), w = kTwoPi * std::min(f, sr * 0.45) / sr, al = std::sin(w) / (2 * q), c = std::cos(w);
        norm(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
    }
    void shelf(double f, double db, double sr, bool high)
    {
        const double A = std::pow(10.0, db / 40.0), w = kTwoPi * std::min(f, sr * 0.45) / sr, c = std::cos(w), s = std::sin(w);
        const double al = s / 2 * std::sqrt(2.0), sq = 2 * std::sqrt(A) * al;
        if (high) norm(A * ((A + 1) + (A - 1) * c + sq), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sq),
                       (A + 1) - (A - 1) * c + sq, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sq);
        else norm(A * ((A + 1) - (A - 1) * c + sq), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sq),
                  (A + 1) + (A - 1) * c + sq, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sq);
    }
    float tick(float x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y;
        return (float)y;
    }
};

// oscillators: 0 sine, 1 triangle, 2 saw (PolyBLEP), 3 square / pulse (PolyBLEP)
inline double blep(double t, double dt)
{
    if (t < dt) { t /= dt; return t + t - t * t - 1.0; }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return t * t + t + t + 1.0; }
    return 0.0;
}
struct Osc
{
    double ph = 0;
    float tick(int wave, double hz, double sr, float pw = 0.5f)
    {
        const double dt = std::min(0.45, std::fabs(hz) / sr);
        const double t = ph;
        ph += dt; if (ph >= 1.0) ph -= 1.0;
        switch (wave)
        {
            case 0: return (float)std::sin(kTwoPi * t);
            case 1: return (float)(t < 0.5 ? 4 * t - 1 : 3 - 4 * t);
            case 2: return (float)(2 * t - 1 - blep(t, dt));
            default:
            {
                double v = t < pw ? 1.0 : -1.0;
                v += blep(t, dt);
                double t2 = t - pw; if (t2 < 0) t2 += 1.0;
                v -= blep(t2, dt);
                return (float)v;
            }
        }
    }
};

// waveshapers: 0 tanh, 1 hard clip, 2 foldback, 3 tube (asymmetric), 4 fuzz (x/(1+|x|) after gain), 5 sine fold
inline float shape(float x, int type, float drive)
{
    if (drive <= 1.0f && type != 2 && type != 5) return x;
    const float g = std::max(1.0f, drive);
    float y = x * g;
    switch (type)
    {
        case 0: return std::tanh(y) / std::tanh(std::min(g, 3.0f));
        case 1: return std::min(1.0f, std::max(-1.0f, y));
        case 2: { for (int i = 0; i < 6 && std::fabs(y) > 1.0f; ++i) y = y > 1.0f ? 2.0f - y : -2.0f - y; return y; }
        case 3: return y >= 0 ? (float)std::tanh(y) : (float)(std::tanh(0.6f * y) / 0.6f) * 0.7f;
        case 4: return y / (1.0f + std::fabs(y)) * 1.6f;
        default: return (float)std::sin(std::min(std::max(y * 0.5 * kPi, -8.0 * kPi), 8.0 * kPi));
    }
}

// metallic source: six square waves at inharmonic ratios
struct Metal
{
    double ph[6] = {0, 0, 0, 0, 0, 0}, ratio[6] = {1.0, 1.4823, 1.8005, 2.5455, 2.6276, 3.8968};
    void randomise(Rng& r, int set)
    {
        static const double r909[6] = {1.0, 1.342, 1.2312, 1.6532, 1.9523, 2.1523};
        for (int k = 0; k < 6; ++k)
        {
            ph[k] = r.uni();
            if (set == 1) ratio[k] = r909[k];
            else if (set == 2) ratio[k] = 1.0 + k * r.range(0.27f, 0.6f) + r.range(-0.05f, 0.05f);
        }
    }
    float tick(double base, double sr)
    {
        float v = 0;
        for (int k = 0; k < 6; ++k) { ph[k] += base * ratio[k] / sr; ph[k] -= std::floor(ph[k]); v += ph[k] < 0.5 ? 1.0f : -1.0f; }
        return v / 6.0f;
    }
};

// Freeverb-like stereo reverb (8 damped combs + 4 all-passes per side); size 0.4..1.6, decay = comb feedback
struct Verb
{
    std::vector<float> cb[2][8], ap[2][4];
    int ci[2][8] = {}, ai[2][4] = {};
    float cf[2][8] = {};
    float fb = 0.84f, damp = 0.3f;
    void init(double sr, float size, float feedback, float dampening)
    {
        static const int cl[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617}, al[4] = {556, 441, 341, 225};
        const double k = sr / 44100.0 * size;
        for (int c = 0; c < 2; ++c)
        {
            for (int i = 0; i < 8; ++i) { cb[c][i].assign((size_t)std::max(8.0, (cl[i] + c * 23) * k), 0.0f); ci[c][i] = 0; cf[c][i] = 0; }
            for (int i = 0; i < 4; ++i) { ap[c][i].assign((size_t)std::max(8.0, (al[i] + c * 23) * k), 0.0f); ai[c][i] = 0; }
        }
        fb = std::min(0.985f, feedback); damp = dampening;
    }
    void tick(float in, float& outL, float& outR)
    {
        float o[2];
        for (int c = 0; c < 2; ++c)
        {
            float acc = 0;
            for (int i = 0; i < 8; ++i)
            {
                std::vector<float>& b = cb[c][i]; int& p = ci[c][i];
                const float y = b[(size_t)p];
                cf[c][i] = y * (1 - damp) + cf[c][i] * damp;
                b[(size_t)p] = in + cf[c][i] * fb;
                if (++p >= (int)b.size()) p = 0;
                acc += y;
            }
            for (int i = 0; i < 4; ++i)
            {
                std::vector<float>& b = ap[c][i]; int& p = ai[c][i];
                const float bo = b[(size_t)p];
                b[(size_t)p] = acc + bo * 0.5f;
                acc = bo - acc;
                if (++p >= (int)b.size()) p = 0;
            }
            o[c] = acc * 0.12f;
        }
        outL = o[0]; outR = o[1];
    }
};

struct Sound
{
    std::vector<float> l, r;   // r empty = mono
    std::string name;          // e.g. "Kick 909", for the file name
    float level = 0.8f;        // suggested pad level
    bool gate = false;         // suggested mode (true = Gate)
};

inline void ensureStereo(Sound& s) { if (s.r.empty()) s.r = s.l; }

inline void finish(Sound& s, float peakDb = -1.0f)
{
    for (float& v : s.l) if (!std::isfinite(v)) v = 0;
    for (float& v : s.r) if (!std::isfinite(v)) v = 0;
    // remove DC (a 10 Hz high-pass), then normalise
    auto dc = [](std::vector<float>& b) { float x1 = 0, y1 = 0; for (float& v : b) { const float y = v - x1 + 0.9986f * y1; x1 = v; y1 = y; v = y; } };
    dc(s.l); if (!s.r.empty()) dc(s.r);
    float pk = 1e-9f;
    for (float v : s.l) pk = std::max(pk, std::fabs(v));
    for (float v : s.r) pk = std::max(pk, std::fabs(v));
    const float g = std::pow(10.0f, peakDb / 20.0f) / pk;
    for (float& v : s.l) v *= g;
    for (float& v : s.r) v *= g;
    // trim trailing silence (below -66 dB) and fade the last 2 ms
    size_t last = 0;
    const float th = 0.0005f;
    for (size_t i = 0; i < s.l.size(); ++i) if (std::fabs(s.l[i]) > th || (!s.r.empty() && std::fabs(s.r[i]) > th)) last = i;
    const size_t keep = std::max<size_t>(64, std::min(s.l.size(), last + 64));
    s.l.resize(keep); if (!s.r.empty()) s.r.resize(keep);
    const size_t f = std::min<size_t>(88, keep);
    for (size_t i = 0; i < f; ++i) { const float a = (float)i / (float)f; s.l[keep - 1 - i] *= a; if (!s.r.empty()) s.r[keep - 1 - i] *= a; }
}

// ---------------------------------------------------------------- style character and the processing chain
struct Character
{
    float grit;     // drive
    float lofi;     // bit crush, sample rate reduction, dull top
    float space;    // reverb, echo
    float bright;   // top end
    float len;      // lengths
    float tight;    // short, compressed transients
};
inline Character character(int st)
{
    static const Character c[kNumStyles] = {
        {0.40f, 0.05f, 0.30f, 0.50f, 1.00f, 0.55f},   // techno: dark, driven, roomy
        {0.90f, 0.15f, 0.25f, 0.60f, 1.00f, 0.50f},   // hardtek: very distorted, raw
        {0.20f, 0.00f, 0.55f, 0.85f, 0.90f, 0.65f},   // trance: clean, bright, big plates
        {0.35f, 0.05f, 0.25f, 0.75f, 0.70f, 0.90f},   // drum and bass: tight, snappy, bright
        {0.15f, 0.30f, 0.85f, 0.30f, 1.30f, 0.30f},   // dub: soft, dark, springs and echoes
        {0.03f, 0.15f, 0.95f, 0.40f, 1.70f, 0.10f},   // ambient: clean, long, huge spaces
        {0.30f, 0.75f, 0.30f, 0.35f, 1.00f, 0.45f},   // hip hop: dusty, crushed, warm
        {0.20f, 0.15f, 0.35f, 0.60f, 1.00f, 0.55f},   // house: round, classic
        {0.30f, 0.20f, 0.25f, 0.55f, 0.95f, 0.60f},   // electro: 808, robotic
        {0.95f, 0.55f, 0.55f, 0.45f, 1.10f, 0.50f},   // industrial: harsh, crushed, metallic
    };
    return c[clampStyle(st)];
}

struct Post
{
    int driveType = 0; float drive = 1.0f;
    float keepDyn = 0.85f;                        // 0..1: how much of the dynamics the drive keeps (1 = tail decays as before)
    float hp = 0, lp = 0;                         // 0 = off
    float lowDb = 0, lowHz = 80, midDb = 0, midHz = 400, midQ = 1.0f, highDb = 0, highHz = 6000;
    int bits = 0; int down = 1;                   // bit crush, sample-and-hold factor
    float comp = 0;                               // 0..1
    float verb = 0, verbSize = 1.0f, verbDecay = 0.84f, verbDamp = 0.3f; int verbKind = 0;   // 0 room, 1 plate, 2 spring, 3 hall
    float echo = 0, echoSec = 0.3f, echoFb = 0.4f;
    float width = 0;                              // stereo spread of the dry signal (0..1, Haas)
    // 0.41: style signatures
    float transient = 0;                          // -1..1: softer / harder attacks (transient shaper)
    float tape = 0;                               // 0..1: tape saturation (asymmetric, soft) and high loss
    float wow = 0, wowHz = 0.6f;                  // pitch wobble depth (0..1 = up to 25 cents) and rate
    float vinyl = 0;                              // crackle and hiss layer level
    float ring = 0, ringHz = 300;                 // ring modulation mix and frequency
    float gate = 0;                               // gated reverb: hold time in s (0 = off)
    float air = 0;                                // dB at 12 kHz (sheen)
    float monoLow = 0;                            // 1 = sum to mono below ~150 Hz
};

// draws the generic part of the chain from the style (drive, lo-fi, space), scaled by how much this type takes them
inline Post stylePost(int st, Rng& r, float driveAmt, float lofiAmt, float spaceAmt)
{
    const Character c = character(st);
    Post p;
    const float g = c.grit * driveAmt;
    if (r.chance(0.25f + g)) { p.drive = 1.0f + g * r.range(1.0f, 14.0f); static const float w[6] = {4, 2, 1, 2, 2, 0.6f}; p.driveType = r.weighted(w, 6); }
    if (c.lofi * lofiAmt > 0.05f && r.chance(c.lofi * lofiAmt * 1.2f))
    {
        p.bits = (int)r.range(6, 13); p.down = r.chance(0.5f) ? 1 + r.pick(4) : 1;
        p.lp = r.logr(3000, 9000);
    }
    if (r.chance(0.15f + c.space * spaceAmt))
    {
        p.verb = c.space * spaceAmt * r.range(0.15f, 0.6f);
        p.verbKind = st == syDub ? (r.chance(0.6f) ? 2 : 0) : st == syTrance ? (r.chance(0.6f) ? 1 : 3) : st == syAmbient ? 3 : r.pick(3);
        p.verbSize = p.verbKind == 0 ? r.range(0.4f, 0.8f) : r.range(0.8f, 1.5f);
        p.verbDecay = p.verbKind == 3 ? r.range(0.88f, 0.96f) : r.range(0.72f, 0.9f);
        p.verbDamp = r.range(0.15f, 0.6f) * (1.2f - c.bright);
    }
    if (st == syDub && spaceAmt > 0.3f && r.chance(0.55f))
    {   // dub: a tempo echo (dotted eighth, eighth or quarter at the style tempo)
        static const double beats[3] = {0.75, 0.5, 1.0};
        p.echo = r.range(0.25f, 0.5f); p.echoSec = (float)(beats[r.pick(3)] * 60.0 / styleBpm(st)); p.echoFb = r.range(0.35f, 0.65f);
    }
    p.highDb = (c.bright - 0.5f) * r.range(4.0f, 10.0f);
    p.comp = c.tight * r.range(0.2f, 0.8f);
    // 0.41: each style's signature, applied to most of its sounds so that a kit sounds of one place and time
    const float sig = r.range(0.6f, 1.0f);
    switch (clampStyle(st))
    {
        case syTechno:     p.tape = sig * r.range(0.2f, 0.5f); p.lp = p.lp > 0 ? p.lp : r.logr(9000, 15000); p.transient = r.range(0.0f, 0.4f); p.monoLow = 1; break;
        case syHardtek:    p.drive = std::max(p.drive, 1.0f + driveAmt * r.range(3, 10)); p.driveType = r.chance(0.6f) ? 1 : 2; p.keepDyn = r.range(0.5f, 0.85f);
                           p.midDb = r.range(2, 6); p.midHz = r.logr(900, 2500); p.monoLow = 1; p.transient = r.range(0.2f, 0.6f); break;
        case syTrance:     p.air = sig * r.range(2, 6); p.comp = std::max(p.comp, r.range(0.4f, 0.8f)); p.width = std::max(p.width, spaceAmt * r.range(0.2f, 0.6f)); p.transient = r.range(0.1f, 0.4f); break;
        case syDnb:        p.transient = r.range(0.4f, 1.0f); p.hp = p.hp > 0 ? p.hp : r.logr(30, 60); p.air = r.range(1, 4); p.comp = std::max(p.comp, r.range(0.5f, 0.9f)); break;
        case syDub:        p.tape = sig * r.range(0.4f, 0.9f); p.wow = sig * r.range(0.2f, 0.7f); p.vinyl = lofiAmt * r.range(0.0f, 0.03f); p.lp = p.lp > 0 ? std::min(p.lp, r.logr(4000, 8000)) : r.logr(4000, 8000); p.transient = r.range(-0.5f, 0.0f); break;
        case syAmbient:    p.transient = r.range(-1.0f, -0.4f); p.lp = p.lp > 0 ? std::min(p.lp, r.logr(5000, 11000)) : r.logr(5000, 11000); p.width = std::max(p.width, r.range(0.3f, 0.9f)); p.wow = r.range(0.0f, 0.3f);
                           if (spaceAmt > 0.2f) { p.verb = std::max(p.verb, spaceAmt * r.range(0.3f, 0.6f)); p.verbKind = 3; p.verbDecay = r.range(0.9f, 0.97f); p.verbSize = r.range(1.1f, 1.6f); } break;
        case syHipHop:     p.vinyl = lofiAmt * r.range(0.01f, 0.05f); p.tape = sig * r.range(0.3f, 0.7f); if (r.chance(0.8f * lofiAmt)) { p.bits = (int)r.range(10, 13); p.down = 1 + r.pick(2); }
                           p.lp = p.lp > 0 ? std::min(p.lp, r.logr(6000, 11000)) : r.logr(6000, 11000); p.wow = r.range(0.0f, 0.3f); break;
        case syHouse:      p.tape = sig * r.range(0.1f, 0.4f); p.air = r.range(0, 3); p.transient = r.range(0.0f, 0.3f); break;
        case syElectro:    if (r.chance(0.4f)) { p.ring = r.range(0.05f, 0.25f); p.ringHz = r.logr(200, 1500); } if (r.chance(0.4f * lofiAmt + 0.1f)) p.bits = (int)r.range(8, 12); p.transient = r.range(0.2f, 0.6f); break;
        default:           p.drive = std::max(p.drive, 1.0f + driveAmt * r.range(4, 16)); { static const float w[6] = {1, 2, 3, 1, 3, 2}; p.driveType = r.weighted(w, 6); }
                           if (r.chance(0.5f)) { p.ring = r.range(0.1f, 0.5f); p.ringHz = r.logr(80, 2000); }
                           if (spaceAmt > 0.3f && r.chance(0.5f)) { p.gate = r.range(0.15f, 0.4f); p.verb = std::max(p.verb, r.range(0.4f, 0.8f)); p.verbKind = 3; p.verbDecay = 0.95f; }
                           p.vinyl = lofiAmt * r.range(0.0f, 0.02f); break;   // industrial
    }
    return p;
}

inline void applyPost(Sound& s, const Post& p, double sr, Rng& r)
{
    if (p.wow > 0.001f)
    {   // 0.41: wow: a slowly moving read position (fractional delay up to ~25 cents)
        const double depth = p.wow * 0.0015 * sr / (kTwoPi * p.wowHz);
        auto wob = [&](std::vector<float>& b) {
            std::vector<float> src(b);
            for (size_t i = 0; i < b.size(); ++i)
            {
                const double d = depth * (1.0 + std::sin(kTwoPi * p.wowHz * i / sr)) + 2.0;
                const double pos = (double)i - d;
                if (pos < 0) { b[i] = 0; continue; }
                const size_t i0 = (size_t)pos; const double f = pos - (double)i0;
                b[i] = (float)(src[i0] * (1 - f) + (i0 + 1 < src.size() ? src[i0 + 1] : 0.0f) * f);
            }
        };
        wob(s.l); if (!s.r.empty()) wob(s.r);
    }
    if (std::fabs(p.transient) > 0.01f)
    {   // 0.41: transient shaper: fast / slow envelope difference boosts (or softens) the attacks
        const float fa = (float)std::exp(-1.0 / (0.0007 * sr)), sa = (float)std::exp(-1.0 / (0.02 * sr));
        float ef = 0, es = 0;
        for (size_t i = 0; i < s.l.size(); ++i)
        {
            const float a = std::fabs(s.l[i]) + (s.r.empty() ? 0.0f : std::fabs(s.r[i]));
            ef = a > ef ? a : fa * ef + (1 - fa) * a;
            es = sa * es + (1 - sa) * a;
            const float g = std::min(4.0f, std::max(0.25f, std::pow((ef + 1e-5f) / (es + 1e-5f), p.transient * 0.6f)));
            s.l[i] *= g; if (!s.r.empty()) s.r[i] *= g;
        }
    }
    const bool st = !s.r.empty();
    std::vector<float>* ch[2] = {&s.l, st ? &s.r : nullptr};
    for (int c = 0; c < (st ? 2 : 1); ++c)
    {
        std::vector<float>& b = *ch[c];
        Biquad lo, mid, hi; Svf hp, lp;
        lo.shelf(p.lowHz, p.lowDb, sr, false); mid.peak(p.midHz, p.midQ, p.midDb, sr); hi.shelf(p.highHz, p.highDb, sr, true);
        if (p.hp > 0) hp.set(p.hp, 0.7, sr);
        if (p.lp > 0) lp.set(p.lp, 0.7, sr);
        float hold = 0; int cnt = 0;
        const float q = p.bits > 0 ? std::pow(2.0f, (float)p.bits - 1.0f) : 0.0f;
        // drive keeps the sound's envelope: the shaped signal is rescaled by (envelope in / envelope out)^keepDyn, so a
        // driven kick or hat still decays (with keepDyn < 1 the tail is lifted, as hard styles want)
        float eIn = 0, eOut = 0;
        const float ea = (float)std::exp(-1.0 / (0.001 * sr)), er = (float)std::exp(-1.0 / (0.03 * sr));
        const bool driven = p.drive > 1.0f || p.driveType == 2 || p.driveType == 5;
        for (float& v : b)
        {
            float x = v;
            if (driven)
            {
                const float y = shape(x, p.driveType, p.drive);
                const float ax = std::fabs(x), ay = std::fabs(y);
                eIn = ax > eIn ? ea * eIn + (1 - ea) * ax : er * eIn + (1 - er) * ax;
                eOut = ay > eOut ? ea * eOut + (1 - ea) * ay : er * eOut + (1 - er) * ay;
                x = y * std::pow((eIn + 1e-5f) / (eOut + 1e-5f), p.keepDyn);
            }
            if (p.lowDb != 0) x = lo.tick(x);
            if (p.midDb != 0) x = mid.tick(x);
            if (p.highDb != 0) x = hi.tick(x);
            if (p.hp > 0) x = hp.hp(x);
            if (p.down > 1) { if (cnt++ % p.down == 0) hold = x; x = hold; }
            if (q > 0) x = std::round(x * q) / q;
            if (p.lp > 0) x = lp.lp(x);
            v = x;
        }
        if (p.tape > 0.01f)
        {   // 0.41: tape: soft asymmetric saturation, then a gentle high loss
            Svf hl; hl.set(16000.0 - 9000.0 * p.tape, 0.6, sr);
            const float g = 1.0f + 3.0f * p.tape;
            for (float& v : b) { const float y = v * g; v = hl.lp((y >= 0 ? std::tanh(y) : std::tanh(0.8f * y) / 0.8f) / std::tanh(g) * 1.0f); }
        }
        if (p.ring > 0.01f)
        {
            double ph = 0;
            for (float& v : b) { ph += p.ringHz / sr; v = v * (1 - p.ring) + v * p.ring * 2.0f * (float)std::sin(kTwoPi * ph); }
        }
        if (p.air != 0)
        {
            Biquad a; a.shelf(12000, p.air, sr, true);
            for (float& v : b) v = a.tick(v);
        }
    }
    if (p.monoLow > 0.5f && st)
    {   // 0.41: the low end in mono (club systems)
        Svf ll, lr; ll.set(150, 0.7, sr); lr.set(150, 0.7, sr);
        for (size_t i = 0; i < s.l.size(); ++i)
        {
            const float lo1 = ll.lp(s.l[i]), lo2 = lr.lp(s.r[i]), m = 0.5f * (lo1 + lo2);
            s.l[i] += m - lo1; s.r[i] += m - lo2;
        }
    }
    if (p.vinyl > 0.0005f)
    {   // 0.41: vinyl: hiss and random crackles over the whole sound
        ensureStereo(s);
        Svf hs; hs.set(5000, 0.7, sr);
        float pk = 1e-6f; for (float v : s.l) pk = std::max(pk, std::fabs(v));
        float env = 0; const float rel = (float)std::exp(-1.0 / (0.15 * sr));
        for (size_t i = 0; i < s.l.size(); ++i)
        {   // follows the sound (no endless hiss after it)
            const float a = std::fabs(s.l[i]) / pk;
            env = a > env ? a : rel * env;
            float v = hs.hp(r.noise()) * 0.15f;
            if (r.chance(0.0004f)) v += r.noise() * 3.0f;
            v *= std::min(1.0f, env * 3.0f) * pk;
            s.l[i] += p.vinyl * v; s.r[i] += p.vinyl * (r.chance(0.5f) ? v : -v);
        }
    }
    if (p.comp > 0.01f)
    {   // a fast peak compressor (glue, punch): ratio up to 6:1 above -18 dB, with make-up
        float env = 0, pk = 1e-6f;
        for (float v : s.l) pk = std::max(pk, std::fabs(v));
        const float th = pk * 0.25f, ratio = 1.0f + p.comp * 5.0f;
        const float att = (float)std::exp(-1.0 / (0.002 * sr)), rel = (float)std::exp(-1.0 / (0.08 * sr));
        for (size_t i = 0; i < s.l.size(); ++i)
        {
            const float a = std::max(std::fabs(s.l[i]), st ? std::fabs(s.r[i]) : 0.0f);
            env = a > env ? att * env + (1 - att) * a : rel * env + (1 - rel) * a;
            const float gr = env > th ? std::pow(th / env, 1.0f - 1.0f / ratio) : 1.0f;
            s.l[i] *= gr; if (st) s.r[i] *= gr;
        }
    }
    if (p.width > 0.01f)
    {   // Haas: the right side a few ms late
        ensureStereo(s);
        const size_t d = (size_t)(sr * 0.012 * p.width);
        for (size_t i = s.r.size(); i-- > d;) s.r[i] = s.r[i - d];
        for (size_t i = 0; i < d && i < s.r.size(); ++i) s.r[i] = 0;
    }
    if (p.echo > 0.01f)
    {
        ensureStereo(s);
        const size_t d = (size_t)(sr * p.echoSec);
        const size_t extra = (size_t)(d * 6);
        s.l.resize(s.l.size() + extra, 0.0f); s.r.resize(s.r.size() + extra, 0.0f);
        Svf fl, fr; fl.set(2200, 0.7, sr); fr.set(2200, 0.7, sr);
        std::vector<float> bl(d, 0.0f), br(d, 0.0f); size_t k = 0;
        for (size_t i = 0; i < s.l.size(); ++i)
        {   // ping-pong, darker at each repeat
            const float el = bl[k], er = br[k];
            bl[k] = fl.lp(s.l[i] + er * p.echoFb); br[k] = fr.lp(el * p.echoFb);
            k = (k + 1) % d;
            s.l[i] += p.echo * el; s.r[i] += p.echo * er;
        }
    }
    if (p.verb > 0.01f)
    {
        ensureStereo(s);
        const size_t extra = (size_t)(sr * (p.verbKind == 3 ? 3.0 : p.verbKind == 1 ? 2.0 : 1.2) * p.verbSize);
        s.l.resize(s.l.size() + extra, 0.0f); s.r.resize(s.r.size() + extra, 0.0f);
        Verb v; v.init(sr, p.verbSize, p.verbDecay, p.verbDamp);
        Svf pre; pre.set(p.verbKind == 2 ? 600 : 150, 0.7, sr);
        Svf sp1, sp2; sp1.set(r.range(1800, 2600), 4.0, sr); sp2.set(r.range(3000, 4000), 3.0, sr);
        for (size_t i = 0; i < s.l.size(); ++i)
        {
            float in = pre.hp(0.5f * (s.l[i] + s.r[i]));
            if (p.verbKind == 2) in = sp1.bp(in) * 1.5f + sp2.bp(in) + in * 0.3f;   // spring: boingy band-passed input
            float wl, wr; v.tick(in, wl, wr);
            if (p.gate > 0.01f) { const double t = i / sr; const float gg = t < p.gate ? 1.0f : (float)std::max(0.0, 1.0 - (t - p.gate) / 0.03); wl *= gg; wr *= gg; }
            s.l[i] += p.verb * wl * 3.0f; s.r[i] += p.verb * wr * 3.0f;
        }
    }
}

inline Sound mono(int n) { Sound s; s.l.assign((size_t)std::max(n, 1), 0.0f); return s; }
inline float att(double t, double a) { return a <= 0 ? 1.0f : (float)std::min(1.0, t / a); }
// decay envelope with a shape: c < 1 = long tail, c > 1 = punchy, truncated end
inline float dec(double t, double tau, double c = 1.0) { return (float)std::exp(-std::pow(std::max(0.0, t) / std::max(1e-4, tau), c)); }

#include "tk_synth_drums.h"
#include "tk_synth_tonal.h"

inline Sound renderRaw(int t, int style, Rng& r, double sr, int root, double bpm);
// one sound of type t for a style; root = MIDI note of the kit's key (E1..D#2), bpm = tempo (0: the style's)
inline Sound render(int t, int style, uint32_t seed, double sr, int root, double bpm = 0.0)
{
    Rng r(seed * 2654435761u + (uint32_t)t * 40503u + (uint32_t)style * 97u + 1u);
    for (int i = 0; i < 4; ++i) r.next();
    style = clampStyle(style);
    if (bpm < 40.0 || bpm > 300.0) bpm = styleBpm(style);
    Sound s = renderRaw(t, style, r, sr, root, bpm);
    // longest sample per type (reverb and echo tails cut with a fade): pads stay playable and light
    static const float cap[kNumTypes] = {0, 2.0f, 1.8f, 1.8f, 0.4f, 1.8f, 1.5f, 2.0f, 2.5f, 1.5f, 8.0f, 6.0f, 3.0f, 10.0f, 10.0f, 5.0f, 5.0f, 4.0f, 10.0f, 3.5f, 0.6f, 3.0f, 10.0f, 10.0f};
    const float mx = t > 0 && t < kNumTypes ? cap[t] * (t == stKick && s.name == "Kick 808" ? 1.5f : 1.0f) : 10.0f;
    const size_t m = (size_t)(mx * sr);
    if (t != stRumble && s.l.size() > m)
    {
        s.l.resize(m); if (!s.r.empty()) s.r.resize(m);
        const size_t f = std::min<size_t>(m, (size_t)(0.08 * sr));
        for (size_t i = 0; i < f; ++i) { const float g = (float)i / (float)f; s.l[m - 1 - i] *= g; if (!s.r.empty()) s.r[m - 1 - i] *= g; }
    }
    return s;
}
inline Sound renderRaw(int t, int style, Rng& r, double sr, int root, double bpm)
{
    switch (t)
    {
        case stKick: return kick(style, r, sr, root);
        case stSnare: return snare(style, r, sr);
        case stClap: return clap(style, r, sr);
        case stHatC: return hat(style, r, sr, false);
        case stHatO: return hat(style, r, sr, true);
        case stRim: return rim(style, r, sr);
        case stTom: return tom(style, r, sr, root);
        case stPerc: return perc(style, r, sr, root);
        case stBassShort: return bass(style, r, sr, root, false, bpm);
        case stBassLong: return bass(style, r, sr, root, true, bpm);
        case stChord: return tonal(style, r, sr, root, 0, bpm);
        case stStab: return tonal(style, r, sr, root, 1, bpm);
        case stPad: return tonal(style, r, sr, root, 2, bpm);
        case stRiser: return riser(style, r, sr, root, bpm);
        case stFx: return fx(style, r, sr, root, bpm);
        case stCrash: return cymbal(style, r, sr, false);
        case stRide: return cymbal(style, r, sr, true);
        case stRumble: return rumble(style, r, sr, root, bpm);
        case st808: return bass(style, r, sr, root, true, bpm, ba808);   // 0.54
        case stShaker: return shaker(style, r, sr);
        case stLead: return lead(style, r, sr, root, bpm);
        default: return Sound();   // Vocal, Break Loop: from the library
    }
}

// a key for a kit (MIDI note of the bass root, E1..D#2)
inline int rootFor(uint32_t seed) { Rng r(seed ^ 0x51ed27u); r.next(); return 28 + r.pick(12); }
inline const char* keyName(int root)
{
    static const char* n[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return n[((root % 12) + 12) % 12];
}

// 16-bit PCM WAV (mono or stereo), TPDF dither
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
