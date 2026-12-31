// MPCtakt sound generator, drums (0.40). Included by tk_synth.h inside namespace tk::syn: no #include here.
#pragma once

// ---------------------------------------------------------------- kick
// layers: click (noise tick, sine blip, FM beater, band noise), body (sine / triangle / sine + 2nd / FM) with a pitch
// sweep of variable shape, sub (sine at the end pitch, its own decay), tok (a short mid sine: hardstyle / gabber punch),
// then drive, EQ, low-pass, optional crush and room.
enum KickArch { kaPunch909, kaBoom808, kaGabber, kaDeepTech, kaTrancePunch, kaSoft, kaDusty, kaTightDnb, kaDistTech, kaElectro, kNumKickArch };
struct KickP
{
    float fStart = 250, fEnd = 50, tauP = 0.03f, curveP = 1.0f;
    float hold = 0.0f, decay = 0.35f, curveA = 1.0f;
    int body = 0; float fmIdx = 0, fmRatio = 1.0f;
    float sub = 0, subDecay = 0.4f;
    float click = 0.3f; int clickType = 0; float clickHz = 3000, clickDec = 0.004f;
    float tok = 0, tokHz = 220, tokDec = 0.04f;
    float noiseTail = 0;
    // 0.41: more of the kick
    float drop2 = 0, tauP2 = 0.15f;          // a second, slower pitch drop (semitones above the end pitch at the start)
    float bodySat = 1.0f;                     // body through a soft clipper (harmonics, rounder or squarer body)
    float knockDb = 0, knockHz = 180, knockQ = 2.0f;   // a resonant "knock" in the low mids
    int noiseCol = 0;                         // tail noise colour (white, pink, brown)
    float clickHp = 0;                        // high-pass of the click (Hz, 0 = none)
};
inline const char* kickName(int a)
{
    static const char* n[kNumKickArch] = {"Kick 909", "Kick 808", "Kick gabber", "Kick deep", "Kick punch", "Kick soft",
                                          "Kick dusty", "Kick tight", "Kick dist", "Kick electro"};
    return n[a];
}
inline int kickArch(int st, Rng& r)
{
    static const float w[kNumStyles][kNumKickArch] = {
        // 909  808  gab  deep tran soft dust dnb  dist elec
        {3.0f, 0.4f, 0.2f, 3.0f, 0.8f, 0.3f, 0.2f, 0.2f, 2.5f, 0.4f},   // techno
        {0.3f, 0.1f, 5.0f, 0.3f, 0.3f, 0.0f, 0.1f, 0.2f, 3.0f, 0.0f},   // hardtek
        {1.0f, 0.1f, 0.3f, 0.6f, 5.0f, 0.1f, 0.0f, 0.4f, 0.5f, 0.1f},   // trance
        {0.6f, 0.6f, 0.1f, 0.2f, 0.6f, 0.2f, 0.4f, 5.0f, 0.4f, 0.3f},   // drum and bass
        {0.4f, 2.0f, 0.0f, 1.5f, 0.0f, 3.0f, 1.5f, 0.0f, 0.1f, 0.4f},   // dub
        {0.1f, 1.5f, 0.0f, 0.6f, 0.0f, 5.0f, 0.8f, 0.0f, 0.0f, 0.3f},   // ambient
        {0.5f, 3.0f, 0.0f, 0.2f, 0.1f, 0.3f, 5.0f, 0.5f, 0.2f, 0.6f},   // hip hop
        {4.0f, 0.6f, 0.0f, 1.0f, 1.0f, 0.4f, 1.5f, 0.2f, 0.3f, 0.4f},   // house
        {0.8f, 3.0f, 0.0f, 0.4f, 0.2f, 0.2f, 0.4f, 0.4f, 0.6f, 5.0f},   // electro
        {0.4f, 0.2f, 2.5f, 0.8f, 0.0f, 0.0f, 1.0f, 0.2f, 5.0f, 0.3f},   // industrial
    };
    return r.weighted(w[clampStyle(st)], kNumKickArch);
}
inline KickP kickParams(int a, Rng& r, int root)
{
    KickP k;
    // 0.41: drawn for every archetype first (the archetype then sets what defines it)
    k.drop2 = r.chance(0.45f) ? r.range(1.0f, 12.0f) : 0.0f; k.tauP2 = r.logr(0.05f, 0.4f);
    k.bodySat = r.chance(0.5f) ? r.range(1.0f, 4.0f) : 1.0f;
    k.knockDb = r.chance(0.5f) ? r.range(-4.0f, 9.0f) : 0.0f; k.knockHz = r.logr(90, 400); k.knockQ = r.range(1.0f, 5.0f);
    k.noiseCol = r.pick(3); k.clickHp = r.chance(0.4f) ? r.logr(500, 4000) : 0.0f;
    // the end pitch: often the key (E1..D#2 = 41..78 Hz, taken down an octave above 62 Hz), otherwise free
    double tuned = noteHz(root); while (tuned > 62.0) tuned *= 0.5; while (tuned < 38.0) tuned *= 2.0;
    const bool useKey = r.chance(0.6f);
    auto fend = [&](float lo, float hi) { return useKey ? (float)std::min<double>(hi + 6, std::max<double>(lo - 6, tuned)) : r.range(lo, hi); };
    switch (a)
    {
        case kaPunch909:
            k.fStart = r.logr(180, 420); k.fEnd = fend(46, 58); k.tauP = r.logr(0.012f, 0.04f); k.curveP = r.range(0.7f, 1.3f);
            k.decay = r.logr(0.18f, 0.45f); k.curveA = r.range(0.9f, 1.6f); k.body = r.chance(0.3f) ? 1 : 0;
            k.click = r.range(0.2f, 0.7f); k.clickType = r.chance(0.6f) ? 0 : 3; k.clickHz = r.logr(2000, 6000); k.clickDec = r.logr(0.002f, 0.008f);
            k.noiseTail = r.chance(0.3f) ? r.range(0.02f, 0.08f) : 0; break;
        case kaBoom808:
            k.fStart = r.logr(70, 180); k.fEnd = fend(38, 55); k.tauP = r.logr(0.03f, 0.12f); k.curveP = r.range(0.8f, 1.6f);
            k.decay = r.logr(0.35f, 1.3f); k.curveA = r.range(0.8f, 1.4f); k.body = r.chance(0.3f) ? 2 : 0;
            k.click = r.range(0.0f, 0.25f); k.clickType = 1; k.clickHz = r.logr(800, 2500); k.clickDec = 0.002f;
            k.sub = r.range(0.0f, 0.4f); k.subDecay = k.decay * r.range(0.8f, 1.3f); break;
        case kaGabber:
            k.fStart = r.logr(300, 900); k.fEnd = fend(48, 68); k.tauP = r.logr(0.006f, 0.022f); k.curveP = r.range(0.6f, 1.2f);
            k.hold = r.range(0.0f, 0.06f); k.decay = r.logr(0.18f, 0.6f); k.curveA = r.range(1.2f, 3.0f); k.body = r.pick(3);
            k.click = r.range(0.3f, 0.9f); k.clickType = r.pick(4); k.clickHz = r.logr(1500, 5000); k.clickDec = r.logr(0.003f, 0.012f);
            k.tok = r.range(0.3f, 1.0f); k.tokHz = r.logr(120, 380); k.tokDec = r.logr(0.02f, 0.09f); break;
        case kaDeepTech:
            k.fStart = r.logr(120, 260); k.fEnd = fend(40, 52); k.tauP = r.logr(0.02f, 0.07f); k.curveP = r.range(0.8f, 1.4f);
            k.decay = r.logr(0.22f, 0.55f); k.curveA = r.range(0.9f, 1.6f); k.body = r.chance(0.5f) ? 1 : 0;
            k.click = r.range(0.05f, 0.35f); k.clickType = r.chance(0.5f) ? 3 : 1; k.clickHz = r.logr(1000, 3500); k.clickDec = r.logr(0.002f, 0.006f);
            k.sub = r.range(0.2f, 0.7f); k.subDecay = r.logr(0.25f, 0.7f); k.noiseTail = r.chance(0.4f) ? r.range(0.02f, 0.1f) : 0; break;
        case kaTrancePunch:
            k.fStart = r.logr(220, 480); k.fEnd = fend(48, 60); k.tauP = r.logr(0.01f, 0.03f); k.curveP = r.range(0.8f, 1.3f);
            k.decay = r.logr(0.16f, 0.32f); k.curveA = r.range(1.2f, 2.2f); k.body = 0;
            k.click = r.range(0.5f, 1.0f); k.clickType = r.chance(0.5f) ? 2 : 3; k.clickHz = r.logr(2500, 7000); k.clickDec = r.logr(0.002f, 0.006f);
            k.tok = r.chance(0.4f) ? r.range(0.1f, 0.4f) : 0; k.tokHz = r.logr(150, 260); k.tokDec = 0.03f; break;
        case kaSoft:
            k.fStart = r.logr(70, 150); k.fEnd = fend(40, 56); k.tauP = r.logr(0.03f, 0.1f); k.curveP = 1.0f;
            k.decay = r.logr(0.18f, 0.6f); k.curveA = r.range(0.8f, 1.2f); k.body = r.chance(0.5f) ? 1 : 0;
            k.click = r.range(0.0f, 0.12f); k.clickType = 3; k.clickHz = r.logr(600, 1500); k.clickDec = 0.005f; break;
        case kaDusty:
            k.fStart = r.logr(110, 260); k.fEnd = fend(45, 65); k.tauP = r.logr(0.015f, 0.05f); k.curveP = r.range(0.8f, 1.3f);
            k.decay = r.logr(0.18f, 0.5f); k.curveA = r.range(0.8f, 1.6f); k.body = r.pick(3);
            k.click = r.range(0.2f, 0.6f); k.clickType = r.chance(0.6f) ? 3 : 0; k.clickHz = r.logr(900, 3000); k.clickDec = r.logr(0.003f, 0.012f);
            k.noiseTail = r.range(0.03f, 0.15f); break;
        case kaTightDnb:
            k.fStart = r.logr(250, 600); k.fEnd = fend(52, 72); k.tauP = r.logr(0.008f, 0.025f); k.curveP = r.range(0.8f, 1.3f);
            k.decay = r.logr(0.09f, 0.22f); k.curveA = r.range(1.3f, 2.4f); k.body = r.chance(0.3f) ? 1 : 0;
            k.click = r.range(0.5f, 1.0f); k.clickType = r.pick(4); k.clickHz = r.logr(2500, 8000); k.clickDec = r.logr(0.0015f, 0.005f); break;
        case kaDistTech:
            k.fStart = r.logr(160, 400); k.fEnd = fend(42, 56); k.tauP = r.logr(0.015f, 0.05f); k.curveP = r.range(0.7f, 1.4f);
            k.hold = r.range(0.0f, 0.04f); k.decay = r.logr(0.3f, 0.9f); k.curveA = r.range(0.7f, 1.6f); k.body = r.pick(3);
            k.fmIdx = r.chance(0.3f) ? r.range(0.5f, 3.0f) : 0; k.fmRatio = r.range(1.0f, 2.5f);
            k.click = r.range(0.2f, 0.7f); k.clickType = r.pick(4); k.clickHz = r.logr(1500, 5000); k.clickDec = r.logr(0.002f, 0.01f);
            k.sub = r.range(0.0f, 0.4f); k.subDecay = r.logr(0.3f, 0.8f); k.noiseTail = r.chance(0.5f) ? r.range(0.05f, 0.2f) : 0; break;
        default:   // electro
            k.fStart = r.logr(90, 220); k.fEnd = fend(40, 58); k.tauP = r.logr(0.02f, 0.08f); k.curveP = r.range(0.9f, 1.5f);
            k.decay = r.logr(0.25f, 0.8f); k.curveA = r.range(0.8f, 1.4f); k.body = r.chance(0.3f) ? 3 : 0; k.fmIdx = r.range(0.3f, 1.5f); k.fmRatio = r.range(1.5f, 3.5f);
            k.click = r.range(0.1f, 0.5f); k.clickType = 1; k.clickHz = r.logr(1200, 4000); k.clickDec = 0.002f; break;
    }
    return k;
}
inline Sound kickRender(const KickP& k, double sr, Rng& r)
{
    const double len = k.hold + k.decay * 3.2 + 0.05 + (k.sub > 0 ? k.subDecay * 2.0 : 0.0);
    const int n = (int)(sr * len);
    Sound s = mono(n);
    double ph = 0, pm = 0, ps = 0, pt = 0, pc = 0;
    Svf ck, nt; ck.set(k.clickHz, k.clickType == 3 ? 1.5 : 0.8, sr); nt.set(r.logr(300, 1200), 0.8, sr);
    Noise nzc, nzt;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        double f = k.fEnd + (k.fStart - k.fEnd) * dec(t, k.tauP, k.curveP);
        if (k.drop2 > 0) f *= std::pow(2.0, k.drop2 / 12.0 * dec(t, k.tauP2, 1.0));
        ph += f / sr; pm += f * k.fmRatio / sr;
        const float a = t < k.hold ? 1.0f : dec(t - k.hold, k.decay, k.curveA);
        float body;
        switch (k.body)
        {
            case 1: { const double x = ph - std::floor(ph); body = (float)(x < 0.5 ? 4 * x - 1 : 3 - 4 * x); body = 0.6f * body + 0.4f * (float)std::sin(kTwoPi * ph); break; }
            case 2: body = (float)(std::sin(kTwoPi * ph) + 0.35 * std::sin(2 * kTwoPi * ph + 0.5)); break;
            case 3: body = (float)std::sin(kTwoPi * ph + k.fmIdx * dec(t, 0.05) * std::sin(kTwoPi * pm)); break;
            default: body = (float)std::sin(kTwoPi * ph + (k.fmIdx > 0 ? k.fmIdx * dec(t, 0.03) * std::sin(kTwoPi * pm) : 0.0)); break;
        }
        if (k.bodySat > 1.0f) body = std::tanh(body * k.bodySat) / std::tanh(k.bodySat);
        float v = body * a * att(t, 0.0015);
        if (k.sub > 0) { ps += k.fEnd / sr; v += k.sub * (float)std::sin(kTwoPi * ps) * dec(t, k.subDecay, 1.0) * att(t, 0.01); }
        if (k.tok > 0) { pt += k.tokHz * (1 + 0.5 * dec(t, 0.01)) / sr; v += k.tok * (float)std::sin(kTwoPi * pt) * dec(t, k.tokDec, 1.3); }
        if (k.click > 0 && t < 0.05)
        {
            float c;
            switch (k.clickType)
            {
                case 0: c = ck.hp(nzc.tick(r, k.noiseCol == 2 ? 1 : 0)); break;                      // noise tick
                case 1: pc += k.clickHz / sr; c = (float)std::sin(kTwoPi * pc); break;              // sine blip
                case 2: pc += k.clickHz / sr; c = (float)std::sin(kTwoPi * pc + 3.0 * std::sin(kTwoPi * pc * 1.41)); break;   // FM beater
                default: c = ck.bp(r.noise()) * 2.0f; break;                                        // band noise
            }
            v += k.click * c * dec(t, k.clickDec);
        }
        if (k.noiseTail > 0) v += k.noiseTail * nt.bp(nzt.tick(r, k.noiseCol)) * dec(t, k.decay * 0.6) * 2.0f;
        s.l[(size_t)i] = v;
    }
    if (k.knockDb != 0 || k.clickHp > 0)
    {
        Biquad kn; kn.peak(k.knockHz, k.knockQ, k.knockDb, sr);
        for (float& x : s.l) x = kn.tick(x);
    }
    return s;
}
inline Sound kick(int st, Rng& r, double sr, int root)
{
    const int a = kickArch(st, r);
    Sound s = kickRender(kickParams(a, r, root), sr, r);
    Post p = stylePost(st, r, 1.0f, 0.8f, 0.25f);
    switch (a)
    {   // what each archetype needs whatever the style
        case kaGabber: p.keepDyn = r.range(0.2f, 0.6f); p.drive = std::max(p.drive, r.range(6, 30)); p.driveType = r.pick(2) ? 1 : (r.chance(0.5f) ? 0 : 2); p.lp = r.logr(2500, 8000); p.midDb = r.range(-6, 3); p.midHz = r.logr(300, 900); break;
        case kaDistTech: p.keepDyn = r.range(0.5f, 0.85f); p.drive = std::max(p.drive, r.range(3, 12)); { static const float w[6] = {3, 1, 1, 2, 2, 1}; p.driveType = r.weighted(w, 6); } p.lp = r.logr(1500, 6000); break;
        case kaDusty: p.bits = r.chance(0.6f) ? (int)r.range(8, 13) : p.bits; p.lp = r.logr(2500, 7000); p.drive = std::max(p.drive, r.range(1.5f, 4)); p.driveType = 3; break;
        case kaSoft: p.drive = 1.0f; p.lp = r.logr(800, 3000); break;
        case kaBoom808: if (r.chance(0.5f)) { p.drive = std::max(p.drive, r.range(1.5f, 4)); p.driveType = 0; } break;
        case kaTrancePunch: case kaTightDnb: p.comp = std::max(p.comp, r.range(0.5f, 1.0f)); p.highDb += r.range(1, 5); break;
        default: break;
    }
    if (a != kaGabber && a != kaDistTech) p.keepDyn = 1.0f;
    p.comp = std::min(p.comp, 0.4f);
    p.lowDb = r.range(-1, 5); p.lowHz = r.logr(50, 90);
    if (r.chance(0.5f)) { p.midDb = std::min(p.midDb, r.range(-8, -2)); p.midHz = r.logr(250, 600); p.midQ = r.range(0.7f, 2); }
    p.verb *= 0.4f; p.echo = 0;
    applyPost(s, p, sr, r);
    s.name = kickName(a);
    finish(s); s.level = 0.85f; return s;
}

// ---------------------------------------------------------------- rumble (after Forge-style rumble makers)
// 0.41: one shot, rumble only. One kick (not in the output) feeds a long reverb, a dark feedback delay, a tuned
// resonator or a synthetic sub; the result is high-passed, low-passed, distorted, low-passed again and shaped like a
// ducked rumble: silent under the kick, swelling after it, then dying over 1 to 4 beats at the tempo. Played on the
// beat next to the kick, it gives the rolling techno low end.
inline Sound rumble(int st, Rng& r, double sr, int root, double bpm)
{
    static const float wb[4] = {2, 4, 3, 1.5f};
    static const double beatSet[4] = {0.5, 1.0, 2.0, 4.0};
    const double beats = beatSet[r.weighted(wb, 4)];
    const double beat = 60.0 / bpm, len = beats * beat;
    const int n = (int)std::lround(len * sr);
    const KickP kp = kickParams(kickArch(st, r), r, root);
    Sound k1 = kickRender(kp, sr, r);
    static const float wm[5] = {5, 2, 2, 1.5f, 1.5f};
    const int mode = r.weighted(wm, 5);   // 0 reverb, 1 delay, 2 tuned, 3 rolling, 4 synthetic
    const float verbSec = r.logr(1.5f, 8.0f);
    Verb v; v.init(sr, r.range(0.8f, 1.6f), (float)std::min(0.975, std::pow(0.001, (1116.0 / 44100.0) / verbSec)), r.range(0.2f, 0.6f));
    const double dlySec = beat * (double)(std::vector<double>{0.25, 0.375, 0.5, 0.75}[(size_t)r.pick(4)]);
    std::vector<float> dl((size_t)std::max(8.0, dlySec * sr), 0.0f); size_t di = 0; const float dfb = r.range(0.6f, 0.85f);
    Svf dlf; dlf.set(r.logr(150, 500), 0.8, sr);
    double tuned = noteHz(root); while (tuned > 110.0) tuned *= 0.5; while (tuned < 45.0) tuned *= 2.0;
    Svf res1, res2; res1.set(tuned, r.range(4, 12), sr); res2.set(tuned * 1.5, r.range(3, 8), sr);
    Svf hp, lp1, lp2; hp.set(r.logr(25, 45), 0.7, sr); lp1.set(r.logr(80, 260), r.range(0.7f, 2.0f), sr); lp2.set(r.logr(120, 400), 0.7, sr);
    static const float wd[6] = {3, 2, 1, 2, 2, 1};
    const int dType = r.weighted(wd, 6);
    const float drive = std::max(1.5f, character(st).grit * r.range(4, 20) + r.range(1, 4));
    const double duckRel = beat * r.range(0.15f, 0.5f), duckCurve = r.range(0.8f, 2.5f);
    const double rollRate = (double)(std::vector<int>{4, 3, 2, 6}[(size_t)r.pick(4)]) / beat;
    const float rollDepth = r.range(0.3f, 0.8f);
    const double fadeStart = len * r.range(0.4f, 0.8f);
    Svf nz; nz.set(tuned, 2.0, sr); double sph = 0;
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    for (int i = 0; i < n; ++i)
    {
        const float kk = i < (int)k1.l.size() ? k1.l[(size_t)i] : 0.0f;
        float xl = 0, xr = 0;
        switch (mode)
        {
            case 1: { const float y = dl[di]; dl[di] = dlf.lp(kk + y * dfb); di = (di + 1) % dl.size(); xl = xr = y; break; }
            case 2: { float wl, wr; v.tick(kk, wl, wr); const float x = res1.bp(wl + wr) * 3.0f + res2.bp(wl + wr) * 1.5f; xl = xr = x; break; }
            case 4: { sph += tuned / sr; const float x = (nz.bp(r.noise()) * 2.0f + 0.6f * (float)std::sin(kTwoPi * sph)) * dec(i / sr, len * 0.5); xl = xr = x; break; }
            default: { float wl, wr; v.tick(kk, wl, wr); xl = wl * 4.0f; xr = wr * 4.0f; break; }
        }
        float m = hp.hp(0.5f * (xl + xr));
        m = lp1.lp(m);
        m = shape(m, dType, drive);
        m = lp2.lp(m);
        const double t = i / sr;
        float env = (float)(1.0 - std::exp(-std::pow(t / duckRel, duckCurve)));          // swells after the kick
        if (t > fadeStart) env *= (float)std::max(0.0, 1.0 - (t - fadeStart) / (len - fadeStart));   // dies before the next beat
        if (mode == 3) env *= (float)(1.0 - rollDepth * 0.5 * (1.0 + std::cos(kTwoPi * rollRate * t)));
        const float side = 0.05f * (xl - xr);
        s.l[(size_t)i] = m * env + side * env; s.r[(size_t)i] = m * env - side * env;
    }
    Post p; p.highDb = 0; p.comp = 0;
    if (character(st).lofi > 0.3f && r.chance(character(st).lofi)) { p.bits = (int)r.range(8, 12); }
    applyPost(s, p, sr, r);
    float pk = 1e-9f; for (float a2 : s.l) pk = std::max(pk, std::fabs(a2)); for (float a2 : s.r) pk = std::max(pk, std::fabs(a2));
    const float g = 0.89f / pk; for (float& a2 : s.l) a2 *= g; for (float& a2 : s.r) a2 *= g;
    static const char* mn[5] = {"Rumble verb", "Rumble delay", "Rumble tuned", "Rumble roll", "Rumble sub"};
    char b[48];
    if (beats < 1.0) std::snprintf(b, sizeof b, "%s 8th", mn[mode]); else std::snprintf(b, sizeof b, "%s %.0fb", mn[mode], beats);
    s.name = b; s.level = 0.8f; return s;
}

// ---------------------------------------------------------------- snare
enum SnareArch { saS909, saS808, saCrack, saDusty, saBright, saIndus, saDub, saClapSnare, saSoft, kNumSnareArch };
inline Sound snare(int st, Rng& r, double sr)
{
    static const float w[kNumStyles][kNumSnareArch] = {
        // 909  808  crk  dust brgt ind  dub  clsn soft
        {3.0f, 1.0f, 0.6f, 0.4f, 1.0f, 1.5f, 0.3f, 1.5f, 0.3f},   // techno
        {1.0f, 0.2f, 1.0f, 0.2f, 0.6f, 5.0f, 0.0f, 1.0f, 0.0f},   // hardtek
        {1.5f, 0.3f, 0.6f, 0.0f, 5.0f, 0.2f, 0.0f, 2.0f, 0.2f},   // trance
        {0.4f, 0.2f, 5.0f, 0.8f, 1.0f, 0.6f, 0.0f, 0.6f, 0.0f},   // drum and bass
        {0.3f, 0.6f, 0.0f, 1.5f, 0.0f, 0.0f, 5.0f, 0.3f, 1.0f},   // dub
        {0.1f, 0.4f, 0.0f, 0.6f, 0.4f, 0.0f, 0.8f, 0.2f, 5.0f},   // ambient
        {0.3f, 1.2f, 0.6f, 5.0f, 0.0f, 0.2f, 0.3f, 1.0f, 0.4f},   // hip hop
        {4.0f, 1.0f, 0.2f, 1.0f, 1.0f, 0.0f, 0.2f, 2.0f, 0.3f},   // house
        {1.0f, 5.0f, 0.4f, 0.3f, 0.4f, 0.6f, 0.0f, 1.0f, 0.2f},   // electro
        {0.6f, 0.2f, 0.6f, 1.0f, 0.2f, 5.0f, 0.3f, 0.6f, 0.0f},   // industrial
    };
    const int a = r.weighted(w[clampStyle(st)], kNumSnareArch);
    const Character c = character(st);
    float f1 = r.logr(160, 260), f2r = r.range(1.4f, 1.9f), tone = r.range(0.3f, 0.7f), decT = r.logr(0.04f, 0.12f), drop = r.range(0.1f, 0.5f);
    float noise = 1.0f, nHp = r.logr(800, 2500), nLp = r.logr(5000, 12000), decN = r.logr(0.1f, 0.3f), curveN = r.range(0.8f, 1.5f);
    float snap = r.range(0.0f, 0.5f), wires = 0, ring = 0;
    switch (a)
    {
        case saS909: f1 = r.logr(170, 230); tone = r.range(0.4f, 0.8f); decN = r.logr(0.12f, 0.28f); nHp = r.logr(1000, 2500); break;
        case saS808: f1 = r.logr(150, 220); f2r = r.range(1.5f, 1.8f); tone = r.range(0.5f, 0.9f); decT = r.logr(0.06f, 0.16f); noise = r.range(0.5f, 0.9f); nHp = r.logr(2500, 6000); decN = r.logr(0.08f, 0.2f); snap = 0.1f; break;
        case saCrack: f1 = r.logr(200, 320); tone = r.range(0.3f, 0.6f); decT = r.logr(0.03f, 0.07f); drop = r.range(0.3f, 0.8f); nHp = r.logr(2000, 4500); nLp = r.logr(9000, 15000); decN = r.logr(0.07f, 0.16f); curveN = r.range(1.3f, 2.2f); snap = r.range(0.5f, 1.0f); break;
        case saDusty: f1 = r.logr(150, 220); tone = r.range(0.4f, 0.8f); decN = r.logr(0.14f, 0.35f); nLp = r.logr(3500, 7000); snap = r.range(0.2f, 0.6f); wires = r.range(0.0f, 0.5f); break;
        case saBright: f1 = r.logr(180, 260); tone = r.range(0.15f, 0.45f); nHp = r.logr(1800, 4000); nLp = r.logr(10000, 16000); decN = r.logr(0.18f, 0.45f); curveN = r.range(0.7f, 1.0f); break;
        case saIndus: f1 = r.logr(120, 300); tone = r.range(0.3f, 0.8f); nHp = r.logr(500, 2000); decN = r.logr(0.1f, 0.4f); ring = r.range(0.3f, 0.8f); snap = r.range(0.3f, 0.9f); break;
        case saDub: f1 = r.logr(150, 230); tone = r.range(0.4f, 0.8f); decN = r.logr(0.12f, 0.3f); nLp = r.logr(4000, 8000); ring = r.range(0.1f, 0.4f); break;
        case saClapSnare: tone = r.range(0.2f, 0.5f); decN = r.logr(0.12f, 0.3f); break;
        default: f1 = r.logr(150, 220); tone = r.range(0.1f, 0.4f); nHp = r.logr(1500, 4000); nLp = r.logr(4000, 9000); decN = r.logr(0.15f, 0.5f); curveN = r.range(0.6f, 1.0f); snap = 0; break;
    }
    // 0.41: 1 to 4 body modes (drum shell ratios), noise colour, a second slower noise tail, optional tuning to nothing
    // in particular (a fixed tension), snap colour
    const int modes = 1 + r.pick(4);
    static const float shell[4] = {1.0f, 1.59f, 2.14f, 2.30f};
    float mAmp[4], mDec[4]; for (int m = 0; m < 4; ++m) { mAmp[m] = m == 0 ? 1.0f : r.range(0.15f, 0.7f); mDec[m] = decT * r.range(0.4f, 1.2f); }
    static const float ncw[3] = {3.0f, 1.5f, 0.6f};
    const int ncol = r.weighted(ncw, 3);
    const float tail2 = r.chance(0.5f) ? r.range(0.1f, 0.4f) : 0.0f, decN2 = decN * r.range(1.8f, 4.0f);
    const int n = (int)(sr * ((tail2 > 0 ? decN2 : decN) * 4.0f + decT * 2 + 0.06f));
    Sound s = mono(n);
    Svf nh, nl, sn, wr; nh.set(nHp, 0.7, sr); nl.set(nLp, 0.7, sr); sn.set(r.logr(3000, 8000), r.range(0.8f, 3.0f), sr); wr.set(r.logr(2500, 6000), 6.0, sr);
    Noise ns;
    double p1 = 0, p2 = 0, pm[4] = {0, 0, 0, 0};
    std::vector<float> comb(ring > 0 ? (size_t)(sr / r.logr(150, 700)) : 1, 0.0f); size_t cix = 0;
    const int bursts = a == saClapSnare ? 2 + r.pick(3) : 0; const float gap = r.range(0.006f, 0.013f);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        p1 += f1 * (1 + drop * dec(t, 0.012)) / sr; p2 += f1 * f2r * (1 + drop * 0.5 * dec(t, 0.01)) / sr;
        float tn = tone * (float)(std::sin(kTwoPi * p1) + 0.55 * std::sin(kTwoPi * p2)) * dec(t, decT);
        for (int m = 1; m < modes; ++m) { pm[m] += f1 * shell[m] * (1 + drop * 0.3 * dec(t, 0.01)) / sr; tn += tone * mAmp[m] * (float)std::sin(kTwoPi * pm[m]) * dec(t, mDec[m]); }
        float nzv = nl.lp(nh.hp(ns.tick(r, ncol)));
        float env = dec(t, decN, curveN) * att(t, 0.0008);
        if (tail2 > 0) env = std::max(env, tail2 * dec(t, decN2, 0.9));
        if (bursts > 0)
        {
            float be = 0;
            for (int b = 0; b < bursts; ++b) { const double tb = t - (b + 1) * gap; if (tb >= 0) be = std::max(be, dec(tb, 0.006)); }
            env = std::max(env, be);
        }
        float v = tn + noise * nzv * env * 1.4f;
        if (snap > 0) v += snap * sn.bp(r.noise()) * dec(t, 0.004) * 2.0f;
        if (wires > 0) v += wires * wr.bp(nzv) * dec(t, decN * 1.5) * 2.0f;
        if (ring > 0) { const float y = v + ring * comb[cix]; comb[cix] = y * 0.75f; cix = (cix + 1) % comb.size(); v = y; }
        s.l[(size_t)i] = v;
    }
    Post p = stylePost(st, r, 1.0f, 1.0f, 1.0f);
    if (a == saIndus) { p.drive = std::max(p.drive, r.range(4, 18)); static const float w2[6] = {1, 3, 2, 1, 2, 1}; p.driveType = r.weighted(w2, 6); if (r.chance(0.5f)) p.bits = (int)r.range(5, 10); }
    if (a == saDusty) { p.lp = p.lp > 0 ? std::min(p.lp, r.logr(3500, 7000)) : r.logr(3500, 7000); if (r.chance(0.7f)) p.bits = (int)r.range(8, 12); p.drive = std::max(p.drive, r.range(1.5f, 3)); p.driveType = 3; }
    if (a == saDub) { p.verb = std::max(p.verb, r.range(0.4f, 0.8f)); p.verbKind = 2; p.verbSize = r.range(0.9f, 1.4f); p.verbDecay = r.range(0.85f, 0.93f); }
    if (a == saBright) { p.verb = std::max(p.verb, r.range(0.2f, 0.5f)); p.verbKind = 1; p.verbDecay = r.range(0.8f, 0.92f); }
    if (a == saCrack) { p.comp = std::max(p.comp, r.range(0.5f, 1.0f)); p.verb = std::min(p.verb, 0.2f); if (p.verb > 0) p.verbKind = 0; }
    if (a == saSoft) { p.verb = std::max(p.verb, r.range(0.3f, 0.7f)); p.verbKind = 3; p.drive = 1.0f; }
    p.midDb = r.range(-4, 4); p.midHz = r.logr(200, 900);
    p.width = c.space * r.range(0.0f, 0.5f);
    applyPost(s, p, sr, r);
    static const char* nm[kNumSnareArch] = {"Snare 909", "Snare 808", "Snare crack", "Snare dusty", "Snare bright", "Snare metal", "Snare dub", "Snare clap", "Snare soft"};
    s.name = nm[a];
    finish(s); s.level = 0.8f; return s;
}

// ---------------------------------------------------------------- clap
inline Sound clap(int st, Rng& r, double sr)
{
    static const float w[kNumStyles][6] = {   // 808, 909, tight, room, dusty, harsh
        {1.5f, 2.0f, 2.0f, 1.0f, 0.3f, 1.0f}, {0.5f, 1.0f, 1.0f, 0.5f, 0.2f, 4.0f}, {1.0f, 3.0f, 1.0f, 3.0f, 0.0f, 0.2f},
        {0.5f, 1.0f, 4.0f, 0.5f, 0.5f, 0.5f}, {1.0f, 0.5f, 0.2f, 3.0f, 2.0f, 0.0f}, {0.6f, 0.4f, 0.2f, 4.0f, 0.6f, 0.0f},
        {1.0f, 0.6f, 0.6f, 1.0f, 4.0f, 0.2f}, {2.0f, 3.0f, 1.0f, 1.5f, 1.0f, 0.0f}, {4.0f, 1.0f, 1.0f, 0.5f, 0.5f, 0.6f},
        {0.4f, 0.6f, 1.0f, 1.0f, 1.0f, 4.0f}};
    const int a = r.weighted(w[clampStyle(st)], 6);
    const float bpHz = a == 4 ? r.logr(700, 1400) : r.logr(800, 2400), q = r.range(0.7f, 2.5f);
    const int bursts = 2 + r.pick(4);
    float decTail = a == 2 ? r.logr(0.05f, 0.14f) : a == 3 ? r.logr(0.25f, 0.7f) : r.logr(0.1f, 0.35f);
    decTail *= character(st).len;
    const int n = (int)(sr * (decTail * 4.0f + 0.1f));
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    Svf bl, br, hl; bl.set(bpHz, q, sr); br.set(bpHz * r.range(0.93f, 1.07f), q, sr); hl.set(r.logr(400, 900), 0.7, sr);
    float gaps[6]; float acc = 0; for (int b = 0; b < bursts; ++b) { gaps[b] = acc; acc += r.range(0.005f, 0.016f); }
    const float burstDec = r.logr(0.003f, 0.009f);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        float env = 0;
        for (int b = 0; b < bursts; ++b) { const double tb = t - gaps[b]; if (tb >= 0) env = std::max(env, dec(tb, burstDec) * (1.0f - 0.1f * b)); }
        const double tl = t - acc;
        if (tl >= 0) env = std::max(env, 0.75f * dec(tl, decTail, 0.9));
        s.l[(size_t)i] = hl.hp(bl.bp(r.noise())) * env * 2.5f;
        s.r[(size_t)i] = hl.hp(br.bp(r.noise())) * env * 2.5f;
    }
    Post p = stylePost(st, r, 1.0f, 1.0f, 1.0f);
    if (a == 3) { p.verb = std::max(p.verb, r.range(0.3f, 0.7f)); p.verbKind = r.chance(0.5f) ? 3 : 1; p.verbSize = r.range(0.9f, 1.5f); p.verbDecay = r.range(0.84f, 0.94f); }
    if (a == 4) { p.bits = (int)r.range(7, 12); p.lp = r.logr(3000, 6000); p.driveType = 3; p.drive = std::max(p.drive, 2.0f); }
    if (a == 5) { p.drive = std::max(p.drive, r.range(4, 15)); p.driveType = r.pick(2) ? 1 : 2; }
    applyPost(s, p, sr, r);
    static const char* nm[6] = {"Clap 808", "Clap 909", "Clap tight", "Clap room", "Clap dusty", "Clap harsh"};
    s.name = nm[a];
    finish(s); s.level = 0.75f; return s;
}

// ---------------------------------------------------------------- hats and cymbals
inline Sound hat(int st, Rng& r, double sr, bool open)
{
    static const float w[kNumStyles][6] = {   // 808, 909, noise, fm, lofi, tick
        {1.5f, 2.0f, 2.5f, 1.5f, 0.3f, 1.5f}, {1.0f, 1.0f, 2.5f, 1.5f, 0.5f, 1.0f}, {1.0f, 3.0f, 2.0f, 1.0f, 0.0f, 0.6f},
        {0.6f, 1.0f, 3.0f, 0.6f, 0.6f, 2.0f}, {1.0f, 0.6f, 1.0f, 1.0f, 2.0f, 0.6f}, {0.6f, 0.4f, 2.0f, 2.0f, 1.0f, 0.6f},
        {1.5f, 0.6f, 1.0f, 0.4f, 4.0f, 0.6f}, {1.0f, 4.0f, 1.0f, 0.6f, 1.0f, 0.4f}, {4.0f, 1.0f, 1.0f, 1.5f, 0.4f, 1.0f},
        {0.6f, 0.6f, 2.0f, 3.0f, 2.0f, 1.0f}};
    const int a = r.weighted(w[clampStyle(st)], 6);
    // the style's hats: filter range, length, drive (dnb short and bright, ambient long and soft, hip hop dull ...)
    static const float hpS[kNumStyles] = {1.0f, 0.8f, 1.25f, 1.3f, 0.7f, 0.6f, 0.65f, 1.0f, 1.1f, 0.7f};
    static const float decS[kNumStyles] = {1.0f, 1.2f, 1.1f, 0.55f, 1.4f, 1.8f, 0.8f, 1.0f, 0.8f, 1.0f};
    const int sc = clampStyle(st);
    float decay = open ? r.logr(0.15f, 0.9f) : (a == 5 ? r.logr(0.008f, 0.025f) : r.logr(0.02f, 0.09f));
    decay *= decS[sc];
    const double base = r.logr(220, 620);
    Metal m; m.randomise(r, a == 1 ? 1 : a == 3 ? 2 : 0);
    const float nmix = a == 2 ? r.range(0.8f, 1.0f) : a == 4 ? r.range(0.4f, 0.9f) : r.range(0.1f, 0.6f);
    const float fmIdx = r.range(2, 9), fmRatio = r.range(1.2f, 3.7f);
    const int n = (int)(sr * (decay * 4.5f + 0.02f) + (open ? sr * decay * 6.0f : 0.0));
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    Svf bpl, bpr, hpl, hpr; const double bpf = std::min(16000.0, (double)(r.logr(6500, 12500) * hpS[sc])), hpf = r.logr(4000, 9000) * hpS[sc], q = r.range(0.8f, 3.0f);
    bpl.set(bpf, q, sr); bpr.set(bpf * 1.03, q, sr); hpl.set(hpf, 0.7, sr); hpr.set(hpf * 1.02, 0.7, sr);
    const float curve = open ? r.range(0.6f, 1.4f) : r.range(0.8f, 2.0f), attk = open ? r.range(0.0005f, 0.004f) : 0.0003f;
    // 0.41: a sizzle tail (second, longer decay) for open hats, a ring-modulated pair, noise colour
    const float sizzle = open && r.chance(0.5f) ? r.range(0.1f, 0.4f) : 0.0f, decay2 = decay * r.range(2.0f, 4.0f);
    const bool ringPair = r.chance(0.3f); const double rpA = base * r.range(2.0f, 4.0f), rpB = rpA * r.range(1.3f, 1.9f);
    double rpa = 0, rpb = 0; Noise hn; const int hcol = r.chance(0.7f) ? 0 : 1;
    double pc = 0, pm = 0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        float src;
        if (a == 3) { pm += base * fmRatio * 4 / sr; pc += base * 4 / sr; src = (float)std::sin(kTwoPi * pc + fmIdx * std::sin(kTwoPi * pm)) * (1 - nmix) + r.noise() * nmix; }
        else src = m.tick(base, sr) * (1 - nmix) + hn.tick(r, hcol) * nmix;
        if (ringPair) { rpa += rpA / sr; rpb += rpB / sr; src = 0.7f * src + 0.5f * ((rpa - std::floor(rpa) < 0.5 ? 1.0f : -1.0f) * (rpb - std::floor(rpb) < 0.5 ? 1.0f : -1.0f)); }
        float e = dec(t, decay, curve) * att(t, attk);
        if (sizzle > 0) e = std::max(e, sizzle * dec(t, decay2, 1.0) * att(t, attk));
        const float x = src * e;
        s.l[(size_t)i] = hpl.hp(bpl.bp(x) * 2.0f + x * 0.4f);
        s.r[(size_t)i] = hpr.hp(bpr.bp(x) * 2.0f + x * 0.4f);
    }
    Post p = stylePost(st, r, 0.5f, 1.0f, open ? 0.6f : 0.2f);
    if (a == 4) { p.bits = (int)r.range(6, 11); p.down = 1 + r.pick(3); }
    if (sc == syHardtek || sc == syIndustrial) { p.drive = std::max(p.drive, r.range(3, 12)); p.driveType = r.pick(2) ? 1 : 2; }
    if (sc == syAmbient || sc == syDub) p.lp = p.lp > 0 ? std::min(p.lp, r.logr(5000, 9000)) : r.logr(5000, 9000);
    if (sc == syHipHop) { p.lp = p.lp > 0 ? std::min(p.lp, r.logr(4000, 8000)) : r.logr(4000, 8000); }
    p.lowDb = 0; p.comp = 0;
    applyPost(s, p, sr, r);
    static const char* nm[6] = {"808", "909", "noise", "FM", "dusty", "tick"};
    s.name = std::string(open ? "Hat open " : "Hat closed ") + nm[a];
    finish(s); s.level = open ? 0.6f : 0.65f; return s;
}

inline Sound cymbal(int st, Rng& r, double sr, bool ride)
{
    const int a = r.pick(4);   // 0 bright, 1 dark, 2 trashy, 3 bell-heavy (ride) / reverse (crash)
    float decay = (ride ? r.logr(0.6f, 2.0f) : r.logr(1.0f, 3.5f)) * std::min(1.4f, character(st).len);
    const double base = ride ? r.logr(280, 520) : r.logr(320, 700);
    Metal m1, m2; m1.randomise(r, r.pick(3)); m2.randomise(r, 2);
    const int n = (int)(sr * decay * 3.0f);
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    Svf hl, hr, ll, lr; const double hpf = a == 1 ? r.logr(1500, 3500) : r.logr(3000, 7000);
    hl.set(hpf, 0.7, sr); hr.set(hpf * 1.05, 0.7, sr); ll.set(a == 1 ? r.logr(5000, 9000) : 16000, 0.7, sr); lr.set(a == 1 ? 7000 : 16000, 0.7, sr);
    double bell = 0; const double bellHz = r.logr(500, 1100); const float bellAmt = ride ? (a == 3 ? r.range(0.4f, 0.8f) : r.range(0.05f, 0.3f)) : 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const float e = dec(t, decay, r.range(0.95f, 1.0f)) * att(t, 0.0008);
        const float mm = (m1.tick(base, sr) + 0.6f * m2.tick(base * 1.37, sr)) * 0.5f;
        bell += bellHz / sr;
        const float b = bellAmt * (float)(std::sin(kTwoPi * bell) + 0.5 * std::sin(kTwoPi * bell * 2.76)) * dec(t, 0.4);
        const float nl = r.noise() * (a == 2 ? 0.9f : 0.5f), nr = r.noise() * (a == 2 ? 0.9f : 0.5f);
        s.l[(size_t)i] = ll.lp(hl.hp((mm + nl) * e)) + b;
        s.r[(size_t)i] = lr.lp(hr.hp((mm + nr) * e)) + b;
    }
    if (!ride && a == 3) { std::reverse(s.l.begin(), s.l.end()); std::reverse(s.r.begin(), s.r.end()); }
    Post p = stylePost(st, r, a == 2 ? 1.0f : 0.3f, 1.0f, 0.4f);
    p.lowDb = 0; p.comp = 0;
    applyPost(s, p, sr, r);
    static const char* nc[4] = {"Crash bright", "Crash dark", "Crash trash", "Crash reverse"};
    static const char* nr[4] = {"Ride bright", "Ride dark", "Ride trash", "Ride bell"};
    s.name = ride ? nr[a] : nc[a];
    finish(s); s.level = 0.55f; return s;
}

// ---------------------------------------------------------------- rim, tom, perc
inline Sound rim(int st, Rng& r, double sr)
{
    const int a = r.pick(3);   // 0 808 rim, 1 click / clave, 2 rimshot with body
    const int n = (int)(sr * 0.25);
    Sound s = mono(n);
    const double f = a == 1 ? r.logr(1800, 3200) : r.logr(380, 900); double ph = 0, ph2 = 0;
    Svf bp; bp.set(r.logr(1500, 4500), r.range(1.5f, 4.0f), sr);
    const float d1 = a == 1 ? r.logr(0.01f, 0.03f) : r.logr(0.006f, 0.02f);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr; ph += f / sr; ph2 += f * 1.47 / sr;
        float v = (float)(std::sin(kTwoPi * ph) + 0.4 * std::sin(kTwoPi * ph2)) * dec(t, d1) + bp.bp(r.noise()) * 2.5f * dec(t, 0.006);
        if (a == 2) v += 0.5f * (float)std::sin(kTwoPi * ph * 0.42) * dec(t, 0.05);
        s.l[(size_t)i] = v;
    }
    Post p = stylePost(st, r, 0.6f, 1.0f, 0.7f);
    applyPost(s, p, sr, r);
    static const char* nm[3] = {"Rim 808", "Clave", "Rimshot"};
    s.name = nm[a];
    finish(s); s.level = 0.7f; return s;
}

inline Sound tom(int st, Rng& r, double sr, int root)
{
    const int a = r.pick(3);   // 0 808 tom (pure), 1 acoustic-ish (partials + noise), 2 syn tom (sweep)
    double f0 = r.logr(80, 260);
    if (r.chance(0.5f)) { f0 = noteHz(root + 24 + std::vector<int>{0, 3, 5, 7, 10}[(size_t)r.pick(5)]); while (f0 > 280) f0 *= 0.5; }
    const float d = r.logr(0.15f, 0.6f) * character(st).len, sweep = a == 2 ? r.range(0.8f, 2.5f) : r.range(0.1f, 0.6f);
    const int n = (int)(sr * d * 3.5f);
    Sound s = mono(n); double ph = 0, ph2 = 0; Svf nb; nb.set(f0 * 3, 1.0, sr);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr, f = f0 * (1.0 + sweep * dec(t, a == 2 ? 0.08 : 0.03));
        ph += f / sr; ph2 += f * 1.59 / sr;
        float v = (float)std::sin(kTwoPi * ph) * dec(t, d);
        if (a == 1) v += 0.3f * (float)std::sin(kTwoPi * ph2) * dec(t, d * 0.4) + 0.4f * nb.bp(r.noise()) * dec(t, 0.03);
        s.l[(size_t)i] = v + 0.12f * r.noise() * dec(t, 0.006);
    }
    Post p = stylePost(st, r, 0.8f, 1.0f, 0.6f);
    applyPost(s, p, sr, r);
    s.name = f0 > 170 ? "Tom hi" : f0 > 115 ? "Tom mid" : "Tom lo";
    finish(s); s.level = 0.75f; return s;
}

inline Sound perc(int st, Rng& r, double sr, int root)
{
    static const float w[kNumStyles][9] = {   // conga, cowbell, clave/wood, fm blip, metal hit, shaker, zap, tribal, glass
        {1.0f, 1.5f, 1.0f, 2.0f, 2.0f, 1.0f, 1.0f, 1.0f, 0.5f}, {0.4f, 1.0f, 0.5f, 2.0f, 2.0f, 0.4f, 2.0f, 2.0f, 0.2f},
        {0.6f, 0.4f, 1.0f, 2.0f, 1.0f, 1.5f, 1.0f, 0.4f, 1.5f}, {1.0f, 0.4f, 1.0f, 1.0f, 1.5f, 2.0f, 1.0f, 1.0f, 0.5f},
        {2.0f, 0.6f, 1.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.5f}, {1.0f, 0.2f, 1.5f, 1.0f, 1.5f, 1.0f, 0.2f, 0.4f, 3.0f},
        {2.0f, 1.0f, 1.0f, 0.6f, 0.6f, 2.0f, 0.6f, 1.0f, 0.4f}, {2.0f, 2.0f, 1.5f, 1.0f, 0.6f, 2.0f, 0.3f, 0.6f, 0.6f},
        {0.6f, 2.0f, 1.0f, 2.0f, 1.0f, 0.6f, 3.0f, 0.4f, 0.6f}, {0.4f, 0.6f, 0.4f, 1.0f, 4.0f, 0.4f, 1.0f, 2.0f, 0.2f}};
    const int a = r.weighted(w[clampStyle(st)], 9);
    float d = r.logr(0.04f, 0.35f) * character(st).len;
    if (a == 5) d = r.logr(0.05f, 0.18f);
    if (a == 8) d = r.logr(0.3f, 1.5f);
    const int n = (int)(sr * (d * 4.5f + 0.04f));
    Sound s = mono(n);
    double fc = r.logr(250, 1500);
    if (r.chance(0.5f) && a != 5) { fc = noteHz(root + 36 + std::vector<int>{0, 3, 7, 10, 12, 15}[(size_t)r.pick(6)]); }
    const double ratio = std::vector<double>{1.0, 1.414, 2.0, 2.5, 3.5, 0.5, 1.5}[(size_t)r.pick(7)];
    const float idx = r.range(0.8f, 7.0f);
    double pc = 0, pm = 0, p2 = 0;
    double partial[6], pp[6] = {0, 0, 0, 0, 0, 0}; float pdec[6];
    for (int k = 0; k < 6; ++k) { partial[k] = fc * (1 + k * r.range(0.3f, 1.4f)); pdec[k] = d * r.range(0.3f, 1.2f); }
    Svf bp; bp.set(a == 5 ? r.logr(4000, 10000) : r.logr(600, 1400), a == 5 ? 1.0 : 3.0, sr);
    Svf rs; rs.set(fc, 12.0, sr);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        float v = 0;
        switch (a)
        {
            case 0: pc += fc * 0.5 * (1 + 0.5 * dec(t, 0.006)) / sr; v = (float)std::sin(kTwoPi * pc) * dec(t, d) + 0.3f * r.noise() * dec(t, 0.004); break;
            case 1: pc += 540.0 / sr * (fc / 700); p2 += 800.0 / sr * (fc / 700); v = bp.bp((pc - std::floor(pc) < 0.5 ? 1.0f : -1.0f) + (p2 - std::floor(p2) < 0.5 ? 1.0f : -1.0f)) * 1.5f * dec(t, d); break;
            case 2: v = rs.bp(t < 0.0015 ? r.noise() * 4.0f : 0.0f) * 6.0f * dec(t, d * 0.6); break;
            case 3: pm += fc * ratio / sr; pc += fc / sr; v = (float)std::sin(kTwoPi * pc + idx * dec(t, d * 0.5) * std::sin(kTwoPi * pm)) * dec(t, d); break;
            case 4: for (int k = 0; k < 6; ++k) { pp[k] += partial[k] / sr; v += (float)std::sin(kTwoPi * pp[k]) * dec(t, pdec[k]) / 3.0f; } v += 0.2f * r.noise() * dec(t, 0.003); break;
            case 5: v = bp.bp(r.noise()) * 2.0f * dec(t, d, 1.6) * att(t, r.range(0.005f, 0.02f)); break;
            case 6: pc += (fc * 0.3 + fc * 3 * dec(t, 0.02)) / sr; v = (float)std::sin(kTwoPi * pc) * dec(t, d); break;
            case 7: pc += fc * 0.25 * (1 + 0.8 * dec(t, 0.015)) / sr; v = shape((float)std::sin(kTwoPi * pc) * 2.0f, 0, 3.0f) * dec(t, d * 1.5f) + 0.3f * r.noise() * dec(t, 0.01); break;
            default: for (int k = 0; k < 3; ++k) { pp[k] += partial[k] * (k == 0 ? 2 : 2.76 * k) / sr; v += (float)std::sin(kTwoPi * pp[k]) * dec(t, pdec[k] * 2) / 2.0f; } break;
        }
        s.l[(size_t)i] = v;
    }
    Post p = stylePost(st, r, 0.8f, 1.0f, 0.8f);
    p.width = r.range(0.0f, 0.6f);
    applyPost(s, p, sr, r);
    static const char* nm[9] = {"Conga", "Cowbell", "Wood", "Perc FM", "Metal hit", "Shaker", "Zap", "Tribal", "Glass"};
    s.name = nm[a];
    finish(s); s.level = 0.65f; return s;
}

// ---------------------------------------------------------------- shaker (0.54)
// grains of high band-passed noise: a soft attack (the beads moving), a short decay, one to three grains
inline Sound shaker(int st, Rng& r, double sr)
{
    (void)st;
    const float atk = r.logr(0.006f, 0.03f), decay = r.logr(0.04f, 0.14f);
    const int grains = 1 + r.pick(3);
    const float gap = r.range(0.012f, 0.03f);
    const int n = (int)(sr * (atk + decay * 5.0f + gap * grains + 0.02f));
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    Svf bl, br, hl, hr; const double f = r.logr(5000, 9500), q = r.range(0.7f, 1.8f);
    bl.set(f, q, sr); br.set(f * 1.04, q, sr); hl.set(3000, 0.7, sr); hr.set(3100, 0.7, sr);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        float e = 0.0f;
        for (int g = 0; g < grains; ++g) { const double tg = t - g * gap; if (tg >= 0) e += (g ? 0.5f : 1.0f) * att(tg, atk) * dec(tg - atk, decay, 1.3); }
        s.l[(size_t)i] = hl.hp(bl.bp(r.noise())) * e; s.r[(size_t)i] = hr.hp(br.bp(r.noise())) * e;
    }
    finish(s, -3.0f); s.level = 0.55f; s.name = grains > 1 ? "Shaker Double" : "Shaker";
    return s;
}
