// tk_sendfx.h - MPCtakt's send effects (0.33): a tempo-synced stereo delay, an FDN reverb and a stereo chorus, fed by
// per-pad send levels and returned on the main output. Audio thread only; buffers are allocated once (prepare()).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "tk_fx.h"

namespace tk {

struct OnePole   // y += a (x - y): low-pass; high-pass = x - low-pass
{
    float y = 0.0f, a = 1.0f;
    void setLp(double fc, double sr) { a = (float)(1.0 - std::exp(-2.0 * kPi * std::fmin(fc, sr * 0.45) / sr)); }
    inline float lp(float x) { y += a * (x - y); return y; }
    inline float hp(float x) { y += a * (x - y); return x - y; }
    void clear() { y = 0.0f; }
};

// fractional read in a circular buffer (size: power of two)
struct DelayLine
{
    std::vector<float> buf; int mask = 0, pos = 0;
    void init(int minLen) { int n = 1; while (n < minLen) n <<= 1; buf.assign((size_t)n, 0.0f); mask = n - 1; pos = 0; }
    inline void push(float x) { buf[(size_t)pos] = x; pos = (pos + 1) & mask; }
    inline float read(float d) const   // d samples ago (>= 1)
    {
        float rp = (float)pos - d; while (rp < 0.0f) rp += (float)(mask + 1);
        const int i0 = (int)rp & mask, i1 = (i0 + 1) & mask; const float f = rp - std::floor(rp);
        return buf[(size_t)i0] + (buf[(size_t)i1] - buf[(size_t)i0]) * f;
    }
    inline float tap(int d) const { return buf[(size_t)((pos - d) & mask)]; }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); }
};

// ---- delay: time in samples (smoothed, tape-like when it changes), feedback, ping-pong, width, HP / LP in the loop
struct StereoDelay
{
    DelayLine l, r; OnePole lpL, lpR, hpL, hpR;
    float cur = 0.0f;
    void prepare(double sr) { l.init((int)(sr * 2.6) + 8); r.init((int)(sr * 2.6) + 8); cur = 0.0f; }
    void clear() { l.clear(); r.clear(); lpL.clear(); lpR.clear(); hpL.clear(); hpR.clear(); }
    // in / out are separate buffers; out is added to
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, double sr, float timeSmp, float fb,
                 bool ping, float width, float hp, float lp, float level)
    {
        if (l.buf.empty()) return;
        timeSmp = std::min(std::max(timeSmp, 4.0f), (float)l.mask - 4.0f);
        if (cur <= 0.0f) cur = timeSmp;
        lpL.setLp(lp, sr); lpR.setLp(lp, sr); hpL.setLp(hp, sr); hpR.setLp(hp, sr);
        fb = std::min(std::max(fb, 0.0f), 0.95f);
        for (int i = 0; i < n; ++i)
        {
            cur += (timeSmp - cur) * 0.0005f;
            float dl = l.read(cur), dr = r.read(cur);
            dl = hpL.hp(lpL.lp(dl)); dr = hpR.hp(lpR.lp(dr));
            const float mono = 0.5f * (inL[i] + inR[i]);
            if (ping) { l.push(flushDenorm(mono + fb * dr)); r.push(flushDenorm(fb * dl)); }
            else      { l.push(flushDenorm(inL[i] + fb * dl)); r.push(flushDenorm(inR[i] + fb * dr)); }
            // width: 0 = mono return, 1 = full stereo
            const float m = 0.5f * (dl + dr), s = 0.5f * (dl - dr) * width;
            outL[i] += level * (m + s); outR[i] += level * (m - s);
        }
    }
};

// ---- reverb: 8-line feedback delay network (Hadamard), input diffusion, pre-delay, damping, output HP / LP
struct FdnReverb
{
    static constexpr int N = 8;
    DelayLine line[N], pre, diff[4];
    OnePole damp[N], outLpL, outLpR, outHpL, outHpR;
    int len[N] = {}, diffLen[4] = {};
    double sr = 44100.0, modPh = 0.0;   // 0.34: two lines slowly modulated (less metallic ringing)
    float lastSize = -1.0f;
    void prepare(double rate)
    {
        sr = rate;
        for (auto& d : line) d.init((int)(sr * 0.25));
        pre.init((int)(sr * 0.25));
        static const double dl[4] = {0.0047, 0.0036, 0.0127, 0.0093};   // Dattorro's input diffusers
        for (int k = 0; k < 4; ++k) { diffLen[k] = (int)(dl[k] * sr); diff[k].init(diffLen[k] + 4); }
        lastSize = -1.0f;
    }
    void clear() { for (auto& d : line) d.clear(); pre.clear(); for (auto& d : diff) d.clear(); for (auto& d : damp) d.clear(); outLpL.clear(); outLpR.clear(); outHpL.clear(); outHpR.clear(); }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, float size, float preMs, float dampHz,
                 float hp, float lp, float level)
    {
        if (pre.buf.empty()) return;
        if (size != lastSize)
        {   // line lengths 30..110 ms scaled by size (mutually prime-ish ratios)
            static const double base[N] = {0.0311, 0.0373, 0.0419, 0.0461, 0.0533, 0.0593, 0.0647, 0.0727};
            const double sc = 0.5 + 1.3 * size;
            for (int k = 0; k < N; ++k) len[k] = std::min((int)(base[k] * sc * sr), line[k].mask - 2);
            lastSize = size;
        }
        // decay: RT60 from 0.3 s to 12 s with size
        const double rt60 = 0.3 * std::pow(40.0, (double)size);
        float g[N];
        for (int k = 0; k < N; ++k) { g[k] = (float)std::pow(10.0, -3.0 * len[k] / (rt60 * sr)); damp[k].setLp(dampHz, sr); }
        outLpL.setLp(lp, sr); outLpR.setLp(lp, sr); outHpL.setLp(hp, sr); outHpR.setLp(hp, sr);
        const float preD = std::min(std::max(preMs * 0.001f * (float)sr, 1.0f), (float)pre.mask - 2.0f);
        for (int i = 0; i < n; ++i)
        {
            pre.push(0.5f * (inL[i] + inR[i]));
            float x = pre.read(preD);
            for (int k = 0; k < 4; ++k)   // all-pass diffusion (0.75, 0.75, 0.625, 0.625)
            {
                const float c = k < 2 ? 0.75f : 0.625f;
                const float d = diff[k].tap(diffLen[k]);
                const float y = -c * x + d;
                diff[k].push(flushDenorm(x + c * y));
                x = y;
            }
            modPh += 0.7 / sr; if (modPh >= 1.0) modPh -= 1.0;
            const float m = (float)(0.0003 * sr) * (float)std::sin(2.0 * kPi * modPh);
            float o[N];
            for (int k = 0; k < N; ++k)
                o[k] = damp[k].lp(k == 1 ? line[k].read((float)len[k] + m) : k == 6 ? line[k].read((float)len[k] - m) : line[k].tap(len[k]));
            // Hadamard 8 (normalised): butterflies
            float h[N]; for (int k = 0; k < N; ++k) h[k] = o[k];
            for (int s = 1; s < N; s <<= 1)
                for (int a = 0; a < N; a += 2 * s)
                    for (int b = a; b < a + s; ++b) { const float u = h[b], v = h[b + s]; h[b] = u + v; h[b + s] = u - v; }
            const float nrm = 0.35355339f;   // 1/sqrt(8)
            for (int k = 0; k < N; ++k) line[k].push(flushDenorm(x + g[k] * h[k] * nrm));
            const float l = outHpL.hp(outLpL.lp(o[0] - o[2] + o[4] - o[6] + 0.5f * (o[1] - o[7]))),
                        r = outHpR.hp(outLpR.lp(o[1] - o[3] + o[5] - o[7] + 0.5f * (o[6] - o[0])));
            outL[i] += level * 0.5f * l; outR[i] += level * 0.5f * r;
        }
    }
};

// ---- chorus: two modulated delays (L / R in quadrature), 5..25 ms
struct StereoChorus
{
    DelayLine l, r; double ph = 0.0;
    void prepare(double sr) { l.init((int)(sr * 0.05) + 8); r.init((int)(sr * 0.05) + 8); }
    void clear() { l.clear(); r.clear(); }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, double sr, float depth, float speedHz,
                 float width, float level)
    {
        if (l.buf.empty()) return;
        const double inc = speedHz / sr;
        const float base = (float)(0.012 * sr), dep = (float)(0.008 * sr) * depth;
        const double off = 0.25 * width;   // phase offset of the right side (quarter cycle at full width)
        for (int i = 0; i < n; ++i)
        {
            l.push(inL[i]); r.push(inR[i]);
            ph += inc; if (ph >= 1.0) ph -= 1.0;
            const float ml = base + dep * (float)std::sin(2.0 * kPi * ph), mr = base + dep * (float)std::sin(2.0 * kPi * (ph + off));
            outL[i] += level * l.read(ml); outR[i] += level * r.read(mr);
        }
    }
};

} // namespace tk
