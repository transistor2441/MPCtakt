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
    DelayLine pL, pR;   // 0.57: pre-delay (before the first echo)
    float cur = 0.0f, curPre = -1.0f;
    void prepare(double sr) { l.init((int)(sr * 2.6) + 8); r.init((int)(sr * 2.6) + 8); pL.init((int)(sr * 1.05) + 8); pR.init((int)(sr * 1.05) + 8); cur = 0.0f; curPre = -1.0f; }
    void clear() { l.clear(); r.clear(); pL.clear(); pR.clear(); lpL.clear(); lpR.clear(); hpL.clear(); hpR.clear(); }
    // in / out are separate buffers; out is added to. preSmp: the first echo comes preSmp + timeSmp after the sound
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, double sr, float timeSmp, float fb,
                 bool ping, float width, float hp, float lp, float level, float preSmp = 0.0f)
    {
        if (l.buf.empty()) return;
        preSmp = std::min(std::max(preSmp, 0.0f), (float)pL.mask - 4.0f);
        if (curPre < 0.0f) curPre = preSmp;
        timeSmp = std::min(std::max(timeSmp, 4.0f), (float)l.mask - 4.0f);
        if (cur <= 0.0f) cur = timeSmp;
        lpL.setLp(lp, sr); lpR.setLp(lp, sr); hpL.setLp(hp, sr); hpR.setLp(hp, sr);
        fb = std::min(std::max(fb, 0.0f), 0.95f);
        for (int i = 0; i < n; ++i)
        {
            cur += (timeSmp - cur) * 0.0005f;
            curPre += (preSmp - curPre) * 0.0005f;
            float xl = inL[i], xr = inR[i];
            pL.push(xl); pR.push(xr);
            if (curPre >= 1.0f) { xl = pL.read(curPre); xr = pR.read(curPre); }
            float dl = l.read(cur), dr = r.read(cur);
            dl = hpL.hp(lpL.lp(dl)); dr = hpR.hp(lpR.lp(dr));
            const float mono = 0.5f * (xl + xr);
            if (ping) { l.push(flushDenorm(mono + fb * dr)); r.push(flushDenorm(fb * dl)); }
            else      { l.push(flushDenorm(xl + fb * dl)); r.push(flushDenorm(xr + fb * dr)); }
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
    float lastSize = -1.0f; int lastType = -1;
    float frz = 0.0f;   // 0.57: Freeze, 0..1 (glides): the tail holds (no decay, no damping, no new sound)
    // 0.39: types. Spring: a chain of short all-passes (dispersion: the "boing"); Shimmer: the tail pitched up an octave
    // and fed back into the reverb
    static constexpr int kSpr = 8;
    DelayLine spr[kSpr]; int sprLen[kSpr] = {};
    DelayLine shim; double shimPh = 0.0; float shimFb = 0.0f;
    void prepare(double rate)
    {
        sr = rate;
        for (auto& d : line) d.init((int)(sr * 0.25));
        pre.init((int)(sr * 1.05));   // 0.55: up to a quarter note at 60 BPM (Rev Sync)
        static const double dl[4] = {0.0047, 0.0036, 0.0127, 0.0093};   // Dattorro's input diffusers
        for (int k = 0; k < 4; ++k) { diffLen[k] = (int)(dl[k] * sr); diff[k].init(diffLen[k] + 4); }
        static const double sl[kSpr] = {0.00071, 0.00093, 0.00113, 0.00137, 0.00161, 0.00191, 0.00223, 0.00257};
        for (int k = 0; k < kSpr; ++k) { sprLen[k] = std::max(2, (int)(sl[k] * sr)); spr[k].init(sprLen[k] + 4); }
        shim.init((int)(sr * 0.2));
        lastSize = -1.0f; lastType = -1;
    }
    void clear() { for (auto& d : line) d.clear(); pre.clear(); for (auto& d : diff) d.clear(); for (auto& d : damp) d.clear(); outLpL.clear(); outLpR.clear(); outHpL.clear(); outHpR.clear();
                   for (auto& d : spr) d.clear(); shim.clear(); shimFb = 0.0f; }
    enum { tRoom = 0, tHall, tPlate, tSpring, tShimmer };
    // RT60 of a type at a size (seconds): also used by the REVERB picture
    static double rt60Of(int type, double size)
    {
        switch (type)
        {
            case tRoom: return 0.2 * std::pow(15.0, size);
            case tPlate: return 0.4 * std::pow(20.0, size);
            case tSpring: return 0.5 * std::pow(8.0, size);
            default: return 0.3 * std::pow(40.0, size);
        }
    }
    // 0.55: the Size that gives this decay (the inverse of rt60Of), 0..1
    static double sizeOfRt60(int type, double rt)
    {
        double base, mult;
        switch (type) { case tRoom: base = 0.2; mult = 15.0; break; case tPlate: base = 0.4; mult = 20.0; break; case tSpring: base = 0.5; mult = 8.0; break; default: base = 0.3; mult = 40.0; }
        return std::min(1.0, std::max(0.0, std::log(std::max(rt, 1e-3) / base) / std::log(mult)));
    }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, float size, float preMs, float dampHz,
                 float hp, float lp, float level, int type = tHall, bool freeze = false)
    {
        if (pre.buf.empty()) return;
        const float frzTo = freeze ? 1.0f : 0.0f, frzK = (float)(1.0 / (0.05 * sr));
        if (size != lastSize || type != lastType)
        {   // line lengths 30..110 ms scaled by size (mutually prime-ish ratios); smaller for Room, Plate, Spring
            static const double base[N] = {0.0311, 0.0373, 0.0419, 0.0461, 0.0533, 0.0593, 0.0647, 0.0727};
            const double sc = type == tRoom ? 0.25 + 0.45 * size : type == tPlate ? 0.35 + 0.7 * size : type == tSpring ? 0.4 + 0.5 * size : 0.5 + 1.3 * size;
            for (int k = 0; k < N; ++k) len[k] = std::min((int)(base[k] * sc * sr), line[k].mask - 2);
            lastSize = size; lastType = type;
        }
        const double rt60 = rt60Of(type, size);
        const float dampT = type == tPlate ? std::min(dampHz * 1.6f, 18000.0f) : type == tSpring ? std::min(dampHz, 4500.0f) : dampHz;
        float g[N];
        for (int k = 0; k < N; ++k) { g[k] = (float)std::pow(10.0, -3.0 * len[k] / (rt60 * sr)); damp[k].setLp(dampT, sr); }
        outLpL.setLp(type == tSpring ? std::min(lp, 5000.0f) : lp, sr); outLpR.setLp(type == tSpring ? std::min(lp, 5000.0f) : lp, sr);
        outHpL.setLp(type == tSpring ? std::max(hp, 180.0f) : hp, sr); outHpR.setLp(type == tSpring ? std::max(hp, 180.0f) : hp, sr);
        const float cA = type == tPlate ? 0.8f : type == tRoom ? 0.7f : 0.75f, cB = type == tPlate ? 0.7f : 0.625f;
        const float modDepth = type == tPlate ? 2.0f : type == tSpring ? 3.0f : 1.0f;
        float gMean = 0.0f; for (int k = 0; k < N; ++k) gMean += g[k] / N;
        const float shimK = 0.35f * gMean * gMean;   // 0.39: octave feedback below the loop's own decay, so the tail dies out
        const float preD = std::min(std::max(preMs * 0.001f * (float)sr, 1.0f), (float)pre.mask - 2.0f);
        for (int i = 0; i < n; ++i)
        {
            frz += std::max(-frzK, std::min(frzK, frzTo - frz));
            pre.push(0.5f * (inL[i] + inR[i]) * (1.0f - frz) + (type == tShimmer ? shimK * shimFb * (1.0f - frz) : 0.0f));
            float x = pre.read(preD);
            if (type == tSpring)
                for (int k = 0; k < kSpr; ++k)   // dispersion: short all-passes with a high coefficient
                {
                    const float d = spr[k].tap(sprLen[k]);
                    const float y = -0.65f * x + d;
                    spr[k].push(flushDenorm(x + 0.65f * y));
                    x = y;
                }
            for (int k = 0; k < 4; ++k)   // all-pass diffusion (0.75, 0.75, 0.625, 0.625)
            {
                const float c = k < 2 ? cA : cB;
                const float d = diff[k].tap(diffLen[k]);
                const float y = -c * x + d;
                diff[k].push(flushDenorm(x + c * y));
                x = y;
            }
            modPh += 0.7 / sr; if (modPh >= 1.0) modPh -= 1.0;
            const float m = (float)(0.0003 * sr) * modDepth * (float)std::sin(2.0 * kPi * modPh);
            float o[N];
            for (int k = 0; k < N; ++k)
            {
                const float raw = k == 1 ? line[k].read((float)len[k] + m) : k == 6 ? line[k].read((float)len[k] - m) : line[k].tap(len[k]);
                const float dmp = damp[k].lp(raw);
                o[k] = frz > 0.0f ? dmp + (raw - dmp) * frz : dmp;
            }
            // Hadamard 8 (normalised): butterflies
            float h[N]; for (int k = 0; k < N; ++k) h[k] = o[k];
            for (int s = 1; s < N; s <<= 1)
                for (int a = 0; a < N; a += 2 * s)
                    for (int b = a; b < a + s; ++b) { const float u = h[b], v = h[b + s]; h[b] = u + v; h[b + s] = u - v; }
            const float nrm = 0.35355339f;   // 1/sqrt(8)
            for (int k = 0; k < N; ++k) line[k].push(flushDenorm(x + (g[k] + (0.9995f - g[k]) * frz) * h[k] * nrm));
            const float l = outHpL.hp(outLpL.lp(o[0] - o[2] + o[4] - o[6] + 0.5f * (o[1] - o[7]))),
                        r = outHpR.hp(outLpR.lp(o[1] - o[3] + o[5] - o[7] + 0.5f * (o[6] - o[0])));
            outL[i] += level * 0.5f * l; outR[i] += level * 0.5f * r;
            if (type == tShimmer)
            {   // octave up: two heads reading the tail at double speed, 60 ms windows, crossfaded
                const float sx = 0.25f * (l + r);
                shim.push(sx / (1.0f + std::fabs(sx)));   // soft limit: a loud tail cannot run away
                const double W = 0.06 * sr;
                shimPh += 1.0 / W; if (shimPh >= 1.0) shimPh -= 1.0;   // head position as a fraction of the window
                float acc = 0.0f;
                for (int h = 0; h < 2; ++h)
                {
                    double p = shimPh + 0.5 * h; if (p >= 1.0) p -= 1.0;
                    const float d = (float)((1.0 - p) * W) + 2.0f;   // delay shrinks at one sample per sample: double speed
                    const float w = (float)std::sin(kPi * p);
                    acc += w * w * shim.read(d);
                }
                shimFb = flushDenorm(acc);
            }
        }
    }
};

// ---- chorus: two modulated delays (L / R in quadrature), 5..25 ms
struct StereoChorus
{
    // 0.57.2: three modes. Chorus: 12 ms +- 8 ms x depth (Rich: a second pair of voices, a third of a cycle later).
    // Flanger: 2.5 ms +- 2 ms x depth with feedback 0.7 (Rich: 0.85). Phaser: 4 all-pass stages (Rich: 8) whose corner
    // sweeps 200 Hz .. 200 x (1 + 14 x depth) Hz, feedback 0.5, mixed with the sound they take so the notches show.
    enum { mChorus = 0, mFlanger = 1, mPhaser = 2 };
    DelayLine l, r; double ph = 0.0; OnePole lpL, lpR, hpL, hpR; float fbL = 0.0f, fbR = 0.0f;
    float apL[8] = {}, apR[8] = {};
    void prepare(double sr) { l.init((int)(sr * 0.05) + 8); r.init((int)(sr * 0.05) + 8); }
    void clear() { l.clear(); r.clear(); lpL.clear(); lpR.clear(); hpL.clear(); hpR.clear(); fbL = fbR = 0.0f; for (int k = 0; k < 8; ++k) apL[k] = apR[k] = 0.0f; }
    static double baseMs(bool flanger) { return flanger ? 2.5 : 12.0; }
    static double depthMs(bool flanger) { return flanger ? 2.0 : 8.0; }
    static double phaserLoHz() { return 200.0; }
    static double phaserHiHz(float depth) { return 200.0 * (1.0 + 14.0 * depth); }
    static float apStage(float x, float& z, float a) { const float y = -a * x + z; z = flushDenorm(x + a * y); return y; }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, double sr, float depth, float speedHz,
                 float width, float level, float hp = 20.0f, float lp = 20000.0f, int mode = mChorus, bool rich = false)
    {
        if (l.buf.empty()) return;
        const double inc = speedHz / sr;
        const bool fl = mode == mFlanger;
        const float base = (float)(baseMs(fl) * 0.001 * sr), dep = (float)(depthMs(fl) * 0.001 * sr) * depth;
        const double off = 0.25 * width;   // phase offset of the right side (quarter cycle at full width)
        lpL.setLp(lp, sr); lpR.setLp(lp, sr); hpL.setLp(hp, sr); hpR.setLp(hp, sr);
        const float fb = mode == mFlanger ? (rich ? 0.85f : 0.7f) : mode == mPhaser ? 0.5f : 0.0f;
        const int stages = rich ? 8 : 4;
        const double lo = phaserLoHz(), hi = phaserHiHz(depth);
        for (int i = 0; i < n; ++i)
        {
            ph += inc; if (ph >= 1.0) ph -= 1.0;
            const double sL = std::sin(2.0 * kPi * ph), sR = std::sin(2.0 * kPi * (ph + off));
            float wl, wr;
            if (mode == mPhaser)
            {
                auto coef = [&](double s) { const double f = lo * std::pow(hi / lo, 0.5 + 0.5 * s); const double t = std::tan(kPi * std::min(f, 0.45 * sr) / sr); return (float)((1.0 - t) / (1.0 + t)); };
                const float aL = coef(sL), aR = coef(sR);
                float xl = inL[i] + fb * fbL, xr = inR[i] + fb * fbR;
                for (int k = 0; k < stages; ++k) { xl = apStage(xl, apL[k], aL); xr = apStage(xr, apR[k], aR); }
                fbL = flushDenorm(xl); fbR = flushDenorm(xr);
                wl = 0.5f * (inL[i] + xl); wr = 0.5f * (inR[i] + xr);
            }
            else
            {
                l.push(flushDenorm(inL[i] + fb * fbL)); r.push(flushDenorm(inR[i] + fb * fbR));
                const float ml = base + dep * (float)sL, mr = base + dep * (float)sR;
                wl = l.read(std::max(1.0f, ml)); wr = r.read(std::max(1.0f, mr));
                fbL = wl; fbR = wr;
                if (rich && mode == mChorus)
                {
                    const float ml2 = base + dep * (float)std::sin(2.0 * kPi * (ph + 1.0 / 3.0)), mr2 = base + dep * (float)std::sin(2.0 * kPi * (ph + off + 1.0 / 3.0));
                    wl = 0.7f * (wl + l.read(std::max(1.0f, ml2))); wr = 0.7f * (wr + r.read(std::max(1.0f, mr2)));
                }
            }
            outL[i] += level * hpL.hp(lpL.lp(wl)); outR[i] += level * hpR.hp(lpR.lp(wr));
        }
    }
};

} // namespace tk
