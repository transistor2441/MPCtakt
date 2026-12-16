// tk_fx.h - per-instrument effects of MPCtakt (0.30): filter (classic and sound-design types), 4-band EQ, and the
// Digitakt-style LFOs that modulate them. Audio thread only; no allocation after construction.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <complex>

namespace tk {

constexpr double kPi = 3.14159265358979323846;

inline float fastTanh(float x)   // rational approximation, exact at 0, saturates at +-1 (|x| > 3)
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
inline float flushDenorm(float v) { return std::fabs(v) < 1e-15f ? 0.0f : v; }

// ---- filter types -----------------------------------------------------------------------------
enum FilterType { ftOff = 0, ftLp12, ftLp24, ftHp12, ftHp24, ftBp, ftNotch, ftLadder, ftCombP, ftCombN, ftVowel, ftPhaser,
                  kNumFilterTypes };
enum EqType { eqOff = 0, eqPeak, eqLowShelf, eqHighShelf, eqHp, eqLp, eqBp, eqNotch, kNumEqTypes };

// Cytomic / Simper trapezoidal state-variable filter, one channel
struct Svf
{
    float ic1 = 0.0f, ic2 = 0.0f;
    float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, k = 2.0f;
    void set(double fc, double sr, float kk)
    {
        const double g = std::tan(kPi * std::fmin(fc, sr * 0.49) / sr);
        k = kk; a1 = (float)(1.0 / (1.0 + g * (g + kk))); a2 = (float)g * a1; a3 = (float)g * a2;
    }
    // returns low, band, high through references
    inline void tick(float v0, float& low, float& band, float& high)
    {
        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
        low = v2; band = v1; high = v0 - k * v1 - v2;
    }
    void flush() { ic1 = flushDenorm(ic1); ic2 = flushDenorm(ic2); }
    void clear() { ic1 = ic2 = 0.0f; }
};

// RBJ biquad, transposed direct form II, one channel
struct Biquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;
    inline float tick(float x)
    {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void flush() { z1 = flushDenorm(z1); z2 = flushDenorm(z2); }
    void clear() { z1 = z2 = 0.0f; }
};
// coefficients of one EQ band (Audio EQ Cookbook); a band of type Off is a pass-through
inline void eqCoeffs(int type, double f, double q, double gainDb, double sr, Biquad& o)
{
    f = std::fmin(std::fmax(f, 10.0), sr * 0.49); q = std::fmax(q, 0.05);
    const double A = std::pow(10.0, gainDb / 40.0), w = 2.0 * kPi * f / sr, cw = std::cos(w), sw = std::sin(w);
    const double al = sw / (2.0 * q);
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (type)
    {
        case eqPeak:      b0 = 1 + al * A; b1 = -2 * cw; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * cw; a2 = 1 - al / A; break;
        case eqLowShelf:  { const double s = 2 * std::sqrt(A) * al;
                            b0 = A * ((A + 1) - (A - 1) * cw + s); b1 = 2 * A * ((A - 1) - (A + 1) * cw); b2 = A * ((A + 1) - (A - 1) * cw - s);
                            a0 = (A + 1) + (A - 1) * cw + s; a1 = -2 * ((A - 1) + (A + 1) * cw); a2 = (A + 1) + (A - 1) * cw - s; break; }
        case eqHighShelf: { const double s = 2 * std::sqrt(A) * al;
                            b0 = A * ((A + 1) + (A - 1) * cw + s); b1 = -2 * A * ((A - 1) + (A + 1) * cw); b2 = A * ((A + 1) + (A - 1) * cw - s);
                            a0 = (A + 1) - (A - 1) * cw + s; a1 = 2 * ((A - 1) - (A + 1) * cw); a2 = (A + 1) - (A - 1) * cw - s; break; }
        case eqHp:        b0 = (1 + cw) / 2; b1 = -(1 + cw); b2 = (1 + cw) / 2; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
        case eqLp:        b0 = (1 - cw) / 2; b1 = 1 - cw; b2 = (1 - cw) / 2; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
        case eqBp:        b0 = al; b1 = 0; b2 = -al; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
        case eqNotch:     b0 = 1; b1 = -2 * cw; b2 = 1; a0 = 1 + al; a1 = -2 * cw; a2 = 1 - al; break;
        default: break;
    }
    o.b0 = (float)(b0 / a0); o.b1 = (float)(b1 / a0); o.b2 = (float)(b2 / a0); o.a1 = (float)(a1 / a0); o.a2 = (float)(a2 / a0);
}

// ---- the instrument's filter: one object per instrument, stereo --------------------------------
struct Filter
{
    static constexpr int kCombLen = 4096;   // longest comb delay (20 Hz at 48 kHz = 2400 samples)
    Svf   s1[2], s2[2], vw[2][3];
    float lad[2][4] = {}, ladIn[2][4] = {};
    float comb[2][kCombLen] = {};
    float combLp[2] = {};
    int   combPos = 0;
    float ap[2][6] = {}, apFb[2] = {};
    // current coefficients
    int   type = ftOff;
    bool  post = true;                       // 0.32: Drive after the filter (Post, default) or before it (Pre)
    int   dtype = 0;                         // 0.33: Soft, Tape, Tube, Fold, Clip
    float res = 0.0f, drive = 0.0f, makeup = 1.0f;
    double fc = 20000.0, sr = 44100.0;
    float ladF = 1.0f, ladFb = 0.0f, combD = 2.0f, combFb = 0.0f, apA = 0.0f;
    float vowG[3] = {1.0f, 0.5f, 0.25f};

    void clear()
    {
        for (int c = 0; c < 2; ++c)
        {
            s1[c].clear(); s2[c].clear(); for (auto& v : vw[c]) v.clear();
            std::memset(lad[c], 0, sizeof lad[c]); std::memset(ladIn[c], 0, sizeof ladIn[c]);
            combLp[c] = 0.0f; std::memset(ap[c], 0, sizeof ap[c]); apFb[c] = 0.0f;
        }
        std::memset(comb, 0, sizeof comb);
    }
    void flush()
    {
        for (int c = 0; c < 2; ++c)
        {
            s1[c].flush(); s2[c].flush(); for (auto& v : vw[c]) v.flush();
            for (int i = 0; i < 4; ++i) { lad[c][i] = flushDenorm(lad[c][i]); ladIn[c][i] = flushDenorm(ladIn[c][i]); }
            combLp[c] = flushDenorm(combLp[c]); apFb[c] = flushDenorm(apFb[c]);
            for (float& a : ap[c]) a = flushDenorm(a);
        }
    }
    // cutoff fc (Hz), resonance 0..1, drive 0..1; called once per control chunk
    void set(int t, double f, float r, float d, double rate, bool drivePost = true, int driveType = 0)
    {
        if (t != type) { clear(); type = t; }
        post = drivePost; dtype = driveType;
        sr = rate; fc = std::fmin(std::fmax(f, 20.0), 20000.0); res = std::fmin(std::fmax(r, 0.0f), 1.0f); drive = std::fmin(std::fmax(d, 0.0f), 1.0f);
        makeup = 1.0f / (1.0f + 1.5f * drive);
        switch (type)
        {
            case ftLp12: case ftHp12: case ftBp: case ftNotch:
            {
                const float k = 2.0f - 1.96f * res;
                for (auto& s : s1) s.set(fc, sr, k);
                break;
            }
            case ftLp24: case ftHp24:
            {
                const float k1 = 1.848f, k2 = 0.765f * (1.0f - res) + 0.02f;
                for (auto& s : s1) s.set(fc, sr, k1);
                for (auto& s : s2) s.set(fc, sr, k2);
                break;
            }
            case ftLadder:
            {   // four trapezoidal one-poles, tanh in the feedback (one-sample delay): cutoff where asked
                const double g = std::tan(kPi * std::fmin(fc, sr * 0.45) / sr);
                ladF = (float)(g / (1.0 + g)); ladFb = 3.8f * res;
                break;
            }
            case ftCombP: case ftCombN:
            {
                combD = (float)std::fmin(std::fmax(sr / fc, 2.0), (double)kCombLen - 2.0);
                combFb = (type == ftCombP ? 1.0f : -1.0f) * (0.2f + 0.77f * res);
                break;
            }
            case ftVowel:
            {
                // the cutoff walks through the vowels A E I O U (male formants), resonance narrows the formants
                static const float F[5][3] = {{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010}, {570, 840, 2410}, {300, 870, 2240}};
                const double pos = std::log(fc / 20.0) / std::log(1000.0) * 4.0;   // 0..4
                const int i0 = std::min(3, (int)pos); const float fr = (float)(pos - i0);
                const float k = 0.3f - 0.25f * res;
                for (int c = 0; c < 2; ++c)
                    for (int m = 0; m < 3; ++m) vw[c][m].set(F[i0][m] + (F[i0 + 1][m] - F[i0][m]) * fr, sr, k);
                break;
            }
            case ftPhaser:
            {
                const double t = std::tan(kPi * std::fmin(fc, sr * 0.45) / sr);
                apA = (float)((t - 1.0) / (t + 1.0));
                break;
            }
            default: break;
        }
    }
    inline float sat(float x) const
    {
        const float g = x * (1.0f + 15.0f * drive * drive);
        switch (dtype)
        {
            case 1: { const float y = fastTanh(g + 0.15f * drive) - fastTanh(0.15f * drive); return y * (1.0f - 0.15f * y * y); }   // Tape: soft, slightly asymmetric, compressed peaks
            case 2: return g >= 0.0f ? fastTanh(g) : fastTanh(0.6f * g) / 0.6f * 0.75f;                                              // Tube: asymmetric (even harmonics)
            case 3: { const float y = std::sin(g * 1.3f); return y; }                                                                     // Fold: sine wavefolder
            case 4: return std::fmax(-0.8f, std::fmin(0.8f, g)) * 1.1f;                                                                // Clip: hard clip
            default: return fastTanh(g);                                                                                               // Soft
        }
    }
    inline float pre(float x) const { return drive > 0.0f && !post ? sat(x) : x; }
    // 0.35: Pre drives the filter itself: the input is saturated AND the resonating state is squashed, so the
    // resonance growls and compresses (Post only distorts the filtered sound). Before, Pre and Post sounded alike.
    inline void squash(Svf& s) const
    {
        if (post || drive <= 0.0f) return;
        const float d = 0.6f + 3.0f * drive;
        s.ic1 = fastTanh(s.ic1 * d) / d; s.ic2 = fastTanh(s.ic2 * 0.5f * d) / (0.5f * d);
    }
    // process n frames in place (r == l for mono)
    void process(float* l, float* r, int n)
    {
        if (type == ftOff)
        {   // no filter: Drive alone
            if (drive <= 0.0f) return;
            for (int i = 0; i < n; ++i) l[i] = sat(l[i]) * makeup;
            if (r != l) for (int i = 0; i < n; ++i) r[i] = sat(r[i]) * makeup;
            return;
        }
        float* ch[2] = {l, r};
        for (int c = 0; c < 2; ++c)
        {
            float* x = ch[c];
            switch (type)
            {
                case ftLp12: case ftHp12: case ftBp: case ftNotch:
                    for (int i = 0; i < n; ++i)
                    {
                        float lo, bd, hi; s1[c].tick(pre(x[i]), lo, bd, hi); squash(s1[c]);
                        x[i] = makeup * (type == ftLp12 ? lo : type == ftHp12 ? hi : type == ftBp ? bd * s1[c].k : lo + hi);
                    }
                    break;
                case ftLp24: case ftHp24:
                    for (int i = 0; i < n; ++i)
                    {
                        float lo, bd, hi, lo2, bd2, hi2;
                        s1[c].tick(pre(x[i]), lo, bd, hi); squash(s1[c]);
                        s2[c].tick(type == ftLp24 ? lo : hi, lo2, bd2, hi2); squash(s2[c]);
                        x[i] = makeup * (type == ftLp24 ? lo2 : hi2);
                    }
                    break;
                case ftLadder:
                {
                    float* st = lad[c]; float& yl = ladIn[c][0];
                    const float G = ladF, k = ladFb, comp = 1.0f + 0.8f * res;
                    for (int i = 0; i < n; ++i)
                    {
                        float u = fastTanh(x[i] * (post ? 1.0f : 1.0f + 6.0f * drive) - k * yl);
                        for (int p = 0; p < 4; ++p) { const float v = (u - st[p]) * G; const float y = v + st[p]; st[p] = y + v; u = y; }
                        yl = u;
                        x[i] = u * comp * makeup;
                    }
                    break;
                }
                case ftCombP: case ftCombN:
                {
                    float* buf = comb[c];
                    int pos = combPos;
                    for (int i = 0; i < n; ++i)
                    {
                        float rp = (float)pos - combD; if (rp < 0.0f) rp += (float)kCombLen;
                        const int i0 = (int)rp, i1 = (i0 + 1) & (kCombLen - 1); const float fr = rp - (float)i0;
                        const float d = buf[i0] + (buf[i1] - buf[i0]) * fr;
                        combLp[c] += (d - combLp[c]) * 0.6f;                         // damping of the repeats
                        const float in = pre(x[i]);
                        const float y = in + combFb * combLp[c];
                        buf[pos] = fastTanh(y);
                        pos = (pos + 1) & (kCombLen - 1);
                        x[i] = makeup * 0.6f * (in + y);
                    }
                    if (c == 1 || r == l) combPos = pos;
                    break;
                }
                case ftVowel:
                    for (int i = 0; i < n; ++i)
                    {
                        const float in = pre(x[i]);
                        float sum = 0.0f;
                        for (int m = 0; m < 3; ++m) { float lo, bd, hi; vw[c][m].tick(in, lo, bd, hi); squash(vw[c][m]); sum += bd * vw[c][m].k * vowG[m]; }
                        x[i] = makeup * 2.0f * sum;
                    }
                    break;
                case ftPhaser:
                    for (int i = 0; i < n; ++i)
                    {
                        const float in = pre(x[i]);
                        float v = in + apFb[c] * (0.2f + 0.75f * res);
                        for (int s = 0; s < 6; ++s)
                        {
                            const float y = apA * v + ap[c][s];      // first-order allpass, transposed form
                            ap[c][s] = v - apA * y;
                            v = y;
                        }
                        apFb[c] = v;
                        x[i] = makeup * 0.5f * (in + v);
                    }
                    break;
                default: break;
            }
            if (post && drive > 0.0f && type != ftLadder)
                for (int i = 0; i < n; ++i) x[i] = sat(x[i] / makeup) * makeup;   // Post: saturate the filtered sound
            else if (post && drive > 0.0f) for (int i = 0; i < n; ++i) x[i] = sat(x[i]) * makeup;
            if (r == l) break;   // mono buffer
        }
        flush();
    }

    // 0.32: magnitude (dB) at frequency f of a filter of this type, for the FILTER page's curve. Same structures and
    // coefficients as process() (bilinear forms evaluated on the unit circle); Drive is left out (not linear).
    static double responseDb(int type, double fc, float res, double f, double sr)
    {
        using C = std::complex<double>;
        fc = std::fmin(std::fmax(fc, 20.0), 20000.0); res = std::fmin(std::fmax(res, 0.0f), 1.0f);
        f = std::fmin(f, sr * 0.499);
        const double w = 2.0 * kPi * f / sr;
        const C z1 = std::polar(1.0, -w);                                   // z^-1
        auto sOf = [&](double fcut) { return C(0.0, std::tan(w / 2.0) / std::tan(kPi * std::fmin(fcut, sr * 0.49) / sr)); };
        C h(1.0, 0.0);
        switch (type)
        {
            case ftLp12: case ftHp12: case ftBp: case ftNotch:
            {
                const double k = 2.0 - 1.96 * res; const C s = sOf(fc), d = s * s + k * s + 1.0;
                h = type == ftLp12 ? 1.0 / d : type == ftHp12 ? s * s / d : type == ftBp ? k * s / d : (s * s + 1.0) / d;
                break;
            }
            case ftLp24: case ftHp24:
            {
                const double k1 = 1.848, k2 = 0.765 * (1.0 - res) + 0.02; const C s = sOf(fc);
                const C d1 = s * s + k1 * s + 1.0, d2 = s * s + k2 * s + 1.0;
                h = type == ftLp24 ? 1.0 / (d1 * d2) : (s * s) * (s * s) / (d1 * d2);
                break;
            }
            case ftLadder:
            {
                const C s = sOf(std::fmin(fc, sr * 0.45)), p = 1.0 / (1.0 + s), p4 = p * p * p * p;
                h = (1.0 + 0.8 * res) * p4 / (1.0 + 3.8 * res * z1 * p4);
                break;
            }
            case ftCombP: case ftCombN:
            {
                const double D = std::fmin(std::fmax(sr / fc, 2.0), (double)kCombLen - 2.0);
                const double fb = (type == ftCombP ? 1.0 : -1.0) * (0.2 + 0.77 * res);
                const C lp = 0.6 / (1.0 - 0.4 * z1), zd = std::polar(1.0, -w * D);
                h = 0.6 * (1.0 + 1.0 / (1.0 - fb * lp * zd));
                break;
            }
            case ftVowel:
            {
                static const float F[5][3] = {{730, 1090, 2440}, {530, 1840, 2480}, {270, 2290, 3010}, {570, 840, 2410}, {300, 870, 2240}};
                static const float G[3] = {1.0f, 0.5f, 0.25f};
                const double pos = std::log(fc / 20.0) / std::log(1000.0) * 4.0;
                const int i0 = std::min(3, (int)pos); const double fr = pos - i0;
                const double k = 0.3 - 0.25 * res;
                C sum(0.0, 0.0);
                for (int m = 0; m < 3; ++m)
                {
                    const C s = sOf(F[i0][m] + (F[i0 + 1][m] - F[i0][m]) * fr);
                    sum += G[m] * k * s / (s * s + k * s + 1.0);
                }
                h = 2.0 * sum;
                break;
            }
            case ftPhaser:
            {
                const double t = std::tan(kPi * std::fmin(fc, sr * 0.45) / sr), a = (t - 1.0) / (t + 1.0);
                const C ap = (a + z1) / (1.0 + a * z1);
                C a6 = ap * ap; a6 = a6 * a6 * a6;
                const double fbk = 0.2 + 0.75 * res;
                h = 0.5 * (1.0 + a6 / (1.0 - fbk * z1 * a6));
                break;
            }
            default: break;
        }
        return 20.0 * std::log10(std::fmax(std::abs(h), 1e-6));
    }
};

// ---- 0.33: sample-rate and bit reduction (Digitakt SRR / BR), before the filter --------------------------------
struct Crush
{
    float hold[2] = {0.0f, 0.0f}; double acc = 1.0;
    void clear() { hold[0] = hold[1] = 0.0f; acc = 1.0; }
    // srr: 1 = off .. 64 (keep 1 sample in srr); bits: 16 = off .. 1
    void process(float* l, float* r, int n, float srr, float bits)
    {
        const bool doS = srr > 1.01f, doB = bits < 15.99f;
        if (!doS && !doB) return;
        const float q = std::exp2(std::fmax(1.0f, bits) - 1.0f), iq = 1.0f / q;
        for (int i = 0; i < n; ++i)
        {
            if (doS) { acc += 1.0; if (acc >= srr) { acc -= srr; hold[0] = l[i]; hold[1] = r[i]; } l[i] = hold[0]; if (r != l) r[i] = hold[1]; }
            if (doB) { l[i] = std::round(l[i] * q) * iq; if (r != l) r[i] = std::round(r[i] * q) * iq; }
        }
    }
};

// ---- 4-band EQ, stereo -------------------------------------------------------------------------
struct Eq
{
    Biquad b[4][2];
    int   type[4] = {0, 0, 0, 0};
    float key[4][3] = {};      // freq, q, gain of the last coefficients
    bool  any = false;
    void clear() { for (auto& bb : b) for (auto& q : bb) q.clear(); }
    void set(int band, int t, double f, double q, double g, double sr)
    {
        if (t != type[band]) { b[band][0].clear(); b[band][1].clear(); type[band] = t; key[band][0] = -1.0f; }
        if (t == eqOff) return;
        if ((float)f == key[band][0] && (float)q == key[band][1] && (float)g == key[band][2]) return;
        key[band][0] = (float)f; key[band][1] = (float)q; key[band][2] = (float)g;
        Biquad c; eqCoeffs(t, f, q, g, sr, c);
        for (auto& bq : b[band]) { bq.b0 = c.b0; bq.b1 = c.b1; bq.b2 = c.b2; bq.a1 = c.a1; bq.a2 = c.a2; }
    }
    // 0.32: magnitude (dB) of the 4 bands together at frequency f (exact, from the current coefficients)
    double responseDb(double f, double sr) const
    {
        using C = std::complex<double>;
        const C z1 = std::polar(1.0, -2.0 * kPi * std::fmin(f, sr * 0.499) / sr), z2 = z1 * z1;
        double db = 0.0;
        for (int band = 0; band < 4; ++band)
        {
            if (type[band] == eqOff) continue;
            const Biquad& q = b[band][0];
            const C h = ((double)q.b0 + (double)q.b1 * z1 + (double)q.b2 * z2) / (1.0 + (double)q.a1 * z1 + (double)q.a2 * z2);
            db += 20.0 * std::log10(std::fmax(std::abs(h), 1e-6));
        }
        return db;
    }
    void process(float* l, float* r, int n)
    {
        for (int band = 0; band < 4; ++band)
        {
            if (type[band] == eqOff) continue;
            Biquad& L = b[band][0]; Biquad& R = b[band][1];
            for (int i = 0; i < n; ++i) l[i] = L.tick(l[i]);
            if (r != l) for (int i = 0; i < n; ++i) r[i] = R.tick(r[i]);
            L.flush(); R.flush();
        }
    }
};

// ---- LFO, after the Digitakt: 7 waveforms, Speed x Mult synced to the tempo, 5 trig modes, fade, start phase --------
enum LfoWave { lwTri = 0, lwSine, lwSquare, lwSaw, lwExp, lwRamp, lwRandom, kNumLfoWaves };
enum LfoMode { lmFree = 0, lmTrig, lmHold, lmOne, lmHalf, kNumLfoModes };
struct Lfo
{
    double phase = 0.0, travelled = 0.0, since = 1e9;   // since: seconds since the last trig (1e9: never trigged)
    float  rnd = 0.0f, held = 0.0f, out = 0.0f;
    bool   stopped = false;
    uint32_t seed = 22222u;
    float nextRandom() { seed = seed * 1664525u + 1013904223u; return (float)((seed >> 8) & 0xFFFF) / 32767.5f - 1.0f; }
    static float shape(int w, double p, float rnd)
    {
        switch (w)
        {
            case lwTri:    return (float)(p < 0.25 ? 4.0 * p : p < 0.75 ? 2.0 - 4.0 * p : 4.0 * p - 4.0);
            case lwSine:   return (float)std::sin(2.0 * kPi * p);
            case lwSquare: return p < 0.5 ? 1.0f : -1.0f;
            case lwSaw:    return (float)(2.0 * p - 1.0);
            case lwExp:    return (float)((std::exp(-4.0 * p) - std::exp(-4.0)) / (1.0 - std::exp(-4.0)));   // unipolar, falling
            case lwRamp:   return (float)p;                                                                    // unipolar, rising
            case lwRandom: return rnd;
            default: return 0.0f;
        }
    }
    void trig(int mode, int wave, double startPhase)
    {
        since = 0.0;
        if (mode == lmFree) return;
        if (mode == lmHold) { held = shape(wave, phase, rnd); return; }
        phase = startPhase; travelled = 0.0; stopped = false;
        if (wave == lwRandom) rnd = nextRandom();
    }
    // advance by dt seconds at hz cycles/s (negative = backward), returns the raw shape value
    float advance(int mode, int wave, double hz, double dt, bool everTrigged)
    {
        since += dt;
        const bool oneShot = mode == lmOne || mode == lmHalf;
        if (oneShot && !everTrigged) stopped = true;
        if (!stopped)
        {
            const double d = hz * dt;
            phase += d; travelled += std::fabs(d);
            bool wrapped = false;
            while (phase >= 1.0) { phase -= 1.0; wrapped = true; }
            while (phase < 0.0)  { phase += 1.0; wrapped = true; }
            if (wrapped && wave == lwRandom) rnd = nextRandom();
            const double limit = mode == lmOne ? 1.0 : 0.5;
            if (oneShot && travelled >= limit) stopped = true;
        }
        out = mode == lmHold && since < 1e8 ? held : shape(wave, phase, rnd);
        return out;
    }
    // fade (-1..+1): negative fades in, positive fades out, after each trig; 0 = none
    float fadeGain(float fade) const
    {
        if (fade == 0.0f) return 1.0f;
        const double T = 0.05 + 8.0 * (double)(fade * fade);
        const double x = since >= 1e8 ? 1.0 : std::fmin(1.0, since / T);
        return fade < 0.0f ? (float)x : (float)(1.0 - x);
    }
};

} // namespace tk
