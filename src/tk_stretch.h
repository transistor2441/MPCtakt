// tk_stretch.h - time-stretch of one voice (0.33): WSOLA-style granular playback. The content advances at `rate`
// (host tempo / original tempo) while each grain is read at `pitch` (the pad's tune), so tempo and pitch are
// independent. Grains of G frames overlap by half with Hann windows (constant sum); each new grain starts where the
// content is, moved by up to +-G/4 to the offset whose waveform best matches the end of the grain before it
// (normalised cross-correlation on a decimated window), which keeps transients and periods from smearing.
#pragma once

#include <cmath>

namespace tk {

struct Stretch
{
    struct Grain { double pos = 0.0; int age = 0; bool on = false; };
    Grain g[2];
    int    newest = 0;
    double content = 0.0;      // where the stretched sound is in the file (frames)
    int    G = 2048;           // grain length (frames, even)

    static inline float at(const float* x, int frames, double p)
    {
        if (p < 0.0 || p >= (double)(frames - 1)) return 0.0f;
        const int i = (int)p; const float f = (float)(p - i);
        return x[i] + (x[i + 1] - x[i]) * f;
    }
    // the best start near `want` for a grain continuing the one that is at `prev` (both in file frames)
    static double bestStart(const float* x, int frames, double want, double prev, int G, int dir)
    {
        const int search = G / 4, L = std::min(G / 4, 256);
        if (frames < 4 * G) return want;
        double best = want, bestScore = -1e30;
        for (int o = -search; o <= search; o += 8)
        {
            const double c = want + o;
            double num = 0.0, e1 = 0.0, e2 = 0.0;
            for (int k = 0; k < L; k += 4)
            {
                const float a = at(x, frames, prev + dir * k), b = at(x, frames, c + dir * k);
                num += a * b; e1 += a * a; e2 += b * b;
            }
            const double score = num / std::sqrt(e1 * e2 + 1e-12);
            if (score > bestScore) { bestScore = score; best = c; }
        }
        return best;
    }
    void start(double pos, int grainFrames)
    {
        G = std::max(64, grainFrames & ~1);
        content = pos;
        g[0] = {pos, G / 2, true}; g[1] = {pos, 0, false};   // the first grain starts at full level (no fade-in on the hit)
        newest = 0;
    }
    // one output frame (mono source read on L and R); returns false when nothing is left to play
    // lo / hi: region; loop: wrap the content inside it; rate: content speed; pitch: grain read speed; dir: +1 / -1
    inline bool tick(const float* L, const float* R, int frames, double lo, double hi, bool loop, double rate, double pitch,
                     int dir, float& outL, float& outR)
    {
        outL = outR = 0.0f;
        bool any = false;
        for (Grain& q : g)
        {
            if (!q.on) continue;
            const float w = 0.5f - 0.5f * std::cos(6.283185307f * (float)q.age / (float)G);
            outL += w * at(L, frames, q.pos); outR += w * at(R, frames, q.pos);
            q.pos += dir * pitch; ++q.age;
            if (q.age >= G) q.on = false;
            any = true;
        }
        content += dir * rate;
        const double span = hi - lo;
        if (loop && span > 8.0)
        {
            while (content >= hi) content -= span;
            while (content < lo) content += span;
        }
        const bool inside = dir > 0 ? content < hi : content > lo;
        // half a grain later the other grain starts
        Grain& n = g[newest];
        if (n.age >= G / 2 && (inside || loop))
        {
            Grain& o = g[1 - newest];
            const double s = bestStart(L, frames, content, n.pos, G, dir);
            o.pos = s; o.age = 0; o.on = true; newest = 1 - newest;
        }
        return any || inside;
    }
};

} // namespace tk
