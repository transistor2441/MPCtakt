// MPCtakt sound generator, basses, chords, pads, risers and effects (0.40). Included by tk_synth.h inside
// namespace tk::syn: no #include here.
#pragma once

// ---------------------------------------------------------------- bass
enum BassArch { baSubtract, baRolling, baReese, ba808, baDubSub, baOffbeat, baFM, baAcid, baFold, baDrone, kNumBassArch };
inline Sound bass(int st, Rng& r, double sr, int root, bool longOne, double bpm, int force = -1)   // 0.54: force = an archetype (808)
{
    static const float w[kNumStyles][kNumBassArch] = {
        // sub  roll reese 808  dub  offb fm   acid fold drone
        {2.0f, 4.0f, 0.4f, 0.3f, 0.6f, 0.6f, 1.5f, 2.0f, 0.6f, 0.4f},   // techno
        {1.0f, 1.0f, 1.0f, 0.4f, 0.0f, 0.4f, 1.5f, 3.0f, 4.0f, 0.0f},   // hardtek
        {1.0f, 1.0f, 0.4f, 0.0f, 0.0f, 5.0f, 1.0f, 1.0f, 0.2f, 0.2f},   // trance
        {0.6f, 0.4f, 5.0f, 2.0f, 0.4f, 0.0f, 1.5f, 0.4f, 1.0f, 0.4f},   // drum and bass
        {0.6f, 0.4f, 0.0f, 0.6f, 5.0f, 0.0f, 0.4f, 0.0f, 0.0f, 1.0f},   // dub
        {0.4f, 0.0f, 0.6f, 0.4f, 2.0f, 0.0f, 0.6f, 0.0f, 0.0f, 5.0f},   // ambient
        {1.0f, 0.2f, 0.4f, 5.0f, 0.6f, 0.0f, 1.0f, 0.0f, 0.0f, 0.4f},   // hip hop
        {3.0f, 1.5f, 0.2f, 0.6f, 0.6f, 1.5f, 2.0f, 1.0f, 0.0f, 0.2f},   // house
        {1.0f, 1.0f, 0.4f, 3.0f, 0.0f, 0.4f, 3.0f, 1.5f, 0.6f, 0.0f},   // electro
        {1.0f, 1.0f, 1.0f, 0.4f, 0.0f, 0.0f, 2.0f, 1.5f, 5.0f, 0.6f},   // industrial
    };
    const int a = force >= 0 && force < kNumBassArch ? force : r.weighted(w[clampStyle(st)], kNumBassArch);
    const Character c = character(st);
    const double hz = noteHz(root - (root >= 40 ? 12 : 0) + (a == baOffbeat || a == baAcid ? 12 : 0));
    const double beat = 60.0 / bpm;
    float dur = longOne ? (float)(beat * (double)(std::vector<int>{4, 4, 8}[(size_t)r.pick(3)])) : (float)(beat * r.range(0.25f, 0.9f));
    if (a == baDrone && longOne) dur = (float)std::max(3.0, beat * 8);
    if (a == ba808 && longOne) dur = r.range(1.2f, 3.0f);
    int wave = 2; float cut0 = r.logr(150, 600), cutEnv = r.logr(300, 5000), res = r.range(0.7f, 3.0f), decF = r.logr(0.04f, 0.5f);
    float drive = 1.0f; int dType = 0; float glide = 0, det = 0, sub = 0, pw = 0.5f, fmIdx = 0, fmRatio = 1.0f, attack = 0.003f;
    switch (a)
    {
        case baSubtract: wave = r.pick(2) ? 2 : 3; pw = r.range(0.2f, 0.5f); sub = r.range(0.0f, 0.6f); break;
        case baRolling: wave = r.pick(2) ? 2 : 3; cut0 = r.logr(120, 350); cutEnv = r.logr(800, 4000); res = r.range(1.5f, 4.0f); decF = r.logr(0.03f, 0.12f); sub = r.range(0.3f, 0.8f); if (!longOne) dur = (float)(beat * r.range(0.2f, 0.45f)); break;
        case baReese: wave = 2; det = r.range(0.004f, 0.02f); cut0 = r.logr(250, 900); cutEnv = r.logr(100, 1500); res = r.range(0.8f, 2.0f); decF = r.logr(0.3f, 1.5f); sub = r.range(0.3f, 0.8f); drive = r.range(1.5f, 5); dType = r.pick(3); break;
        case ba808: wave = 0; glide = r.chance(0.5f) ? r.range(-12, -2) : (r.chance(0.3f) ? r.range(2, 7) : 0); drive = r.range(1.2f, 6); dType = r.chance(0.5f) ? 0 : 3; cut0 = 4000; cutEnv = 0; break;
        case baDubSub: wave = 0; attack = r.logr(0.005f, 0.04f); drive = r.range(1.0f, 1.8f); cut0 = r.logr(200, 600); cutEnv = 0; sub = 0; break;
        case baOffbeat: wave = 2; det = r.range(0.0f, 0.008f); cut0 = r.logr(200, 500); cutEnv = r.logr(1500, 6000); res = r.range(1.0f, 2.5f); decF = r.logr(0.05f, 0.18f); sub = r.range(0.3f, 0.7f); if (!longOne) dur = (float)(beat * 0.45); break;
        case baFM: wave = 0; fmIdx = r.range(1.0f, 8.0f); fmRatio = std::vector<float>{0.5f, 1.0f, 2.0f, 3.0f, 1.5f}[(size_t)r.pick(5)]; decF = r.logr(0.05f, 0.6f); cut0 = r.logr(800, 4000); cutEnv = 0; break;
        case baAcid: wave = r.pick(2) ? 2 : 3; cut0 = r.logr(150, 500); cutEnv = r.logr(1500, 7000); res = r.range(4.0f, 12.0f); decF = r.logr(0.08f, 0.4f); drive = r.range(1.5f, 6); dType = r.pick(2) ? 0 : 3; glide = r.chance(0.3f) ? r.range(-12, 12) : 0; break;
        case baFold: wave = r.pick(3); drive = r.range(3, 12); dType = r.chance(0.6f) ? 2 : 5; cut0 = r.logr(300, 1500); cutEnv = r.logr(500, 4000); res = r.range(1.0f, 3.0f); sub = r.range(0.3f, 0.8f); break;
        default: wave = r.pick(2) ? 0 : 1; attack = r.logr(0.2f, 1.0f); cut0 = r.logr(200, 800); cutEnv = 0; det = r.range(0.001f, 0.006f); break;
    }
    // 0.41: filter slope / type (12 dB, 24 dB, band-pass), grit noise, sub one or two octaves down, drive before or after
    // the filter, a pitch "blip" at the start, filter key tracking
    static const float fw[3] = {3, 3, 1};
    const int ftype = r.weighted(fw, 3);
    const float grit = a == baReese || a == baFold ? r.range(0.0f, 0.15f) : (r.chance(0.2f) ? r.range(0.0f, 0.08f) : 0.0f);
    const double subDiv = r.chance(0.25f) ? 0.25 : 0.5;
    const bool preDrive = r.chance(0.4f);
    const float blip = r.chance(0.35f) ? r.range(2.0f, 12.0f) : 0.0f, blipT = r.logr(0.004f, 0.03f);
    const int n = (int)(sr * (dur + 0.12f));
    Sound s = mono(n);
    Osc o1, o2, o3, os; Svf f, f2; double pm = 0; Noise gn;
    const float lfoHz = r.logr(0.1f, 0.7f);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const double fr = hz * std::pow(2.0, (glide * std::min(1.0, t / std::max(0.05, dur * 0.4)) + blip * dec(t, blipT)) / 12.0);
        float v;
        if (fmIdx > 0) { pm += fr * fmRatio / sr; v = (float)std::sin(kTwoPi * o1.ph + fmIdx * dec(t, decF) * std::sin(kTwoPi * pm)); o1.ph += fr / sr; o1.ph -= std::floor(o1.ph); }
        else
        {
            v = o1.tick(wave, fr, sr, pw);
            if (det > 0) { v = 0.55f * (v + o2.tick(wave, fr * (1 + det * (1 + 0.5 * std::sin(kTwoPi * lfoHz * t))), sr, pw)); v += 0.3f * o3.tick(wave, fr * (1 - det * 0.7), sr, pw); }
        }
        if (grit > 0) v += grit * gn.tick(r, 1);
        if (preDrive && drive > 1.0f) v = shape(v, dType, drive);
        if (wave >= 2 || det > 0)
        {
            if ((i & 7) == 0) { const double c0 = cut0 + cutEnv * dec(t, decF); f.set(c0, res, sr); f2.set(c0, 0.7, sr); }
            v = ftype == 2 ? f.bp(v) * 1.6f : ftype == 1 ? f2.lp(f.lp(v)) : f.lp(v);
        }
        else if (cutEnv == 0 && cut0 < 3000 && a != ba808) { if ((i & 7) == 0) f.set(cut0 * 4, 0.7, sr); v = f.lp(v); }
        if (sub > 0) v += sub * os.tick(0, fr * (a == baOffbeat || a == baAcid ? subDiv : subDiv * 2.0), sr);
        if (!preDrive) v = shape(v, dType, drive);
        const float relT = longOne ? 0.08f : 0.02f;
        const float env = att(t, attack) * (float)std::min(1.0, std::max(0.0, (dur - t) / relT)) * (longOne ? (a == ba808 ? dec(t, dur * 0.7, 1.2) : 1.0f) : dec(t, dur * 0.8, 1.5));
        s.l[(size_t)i] = v * env;
    }
    Post p = stylePost(st, r, 0.6f, 0.6f, a == baDubSub || a == baDrone ? 0.4f : 0.1f);
    p.verb = std::min(p.verb, 0.15f); p.echo = 0; p.lowDb = r.range(0, 3); p.comp = c.tight * 0.5f;
    applyPost(s, p, sr, r);
    static const char* nm[kNumBassArch] = {"Bass sub", "Bass roll", "Bass reese", "Bass 808", "Bass dub", "Bass offbeat", "Bass FM", "Bass acid", "Bass fold", "Bass drone"};
    s.name = std::string(nm[a]) + (longOne ? " long" : "");
    finish(s); s.level = 0.8f; s.gate = longOne && a != ba808; return s;
}

// ---------------------------------------------------------------- chords, stabs, pads
enum TonalArch { taDubChord, taTechStab, taSuperSaw, taOrgan, taEP, taPadWarm, taPadGlass, taStrings, taSquare, taMetalFM, kNumTonalArch };
inline std::vector<int> voicing(int st, Rng& r)
{
    static const std::vector<std::vector<int>> minor = {{0, 3, 7, 10}, {0, 3, 7, 14}, {0, 7, 10, 15}, {0, 3, 10, 14}, {0, 3, 7, 10, 17}};
    static const std::vector<std::vector<int>> open = {{0, 7, 12, 17}, {0, 5, 7, 12}, {0, 7, 14, 19}, {0, 7, 12, 15, 19}, {0, 2, 7, 12}};
    static const std::vector<std::vector<int>> jazz = {{0, 3, 7, 10, 14}, {0, 4, 7, 11, 14}, {0, 3, 10, 14, 17}, {0, 4, 10, 14, 21}, {0, 5, 10, 15}};
    static const std::vector<std::vector<int>> dark = {{0, 1, 7}, {0, 6, 12}, {0, 3, 6, 10}, {0, 7}, {0, 1, 5, 8}};
    const std::vector<std::vector<int>>* set = &minor;
    if (st == syAmbient || st == syTrance) set = r.chance(0.7f) ? &open : &minor;
    else if (st == syHipHop || st == syHouse) set = r.chance(0.75f) ? &jazz : &minor;
    else if (st == syIndustrial || st == syHardtek) set = r.chance(0.6f) ? &dark : &minor;
    else if (st == syDub) set = r.chance(0.7f) ? &minor : &jazz;
    return (*set)[(size_t)r.pick((int)set->size())];
}
inline Sound tonal(int st, Rng& r, double sr, int root, int kind, double bpm)   // kind 0 chord, 1 stab, 2 pad
{
    static const float w[kNumStyles][kNumTonalArch] = {
        // dub  tech ssaw organ EP  warm glass str  sq   fm
        {2.0f, 4.0f, 0.6f, 0.6f, 0.3f, 1.0f, 0.6f, 0.6f, 1.0f, 1.0f},   // techno
        {0.2f, 3.0f, 2.0f, 0.2f, 0.0f, 0.4f, 0.2f, 0.4f, 1.5f, 3.0f},   // hardtek
        {0.2f, 1.0f, 5.0f, 0.4f, 0.2f, 1.5f, 1.5f, 2.0f, 0.6f, 0.4f},   // trance
        {0.6f, 1.5f, 1.0f, 0.4f, 1.5f, 2.0f, 1.5f, 2.0f, 0.6f, 1.0f},   // drum and bass
        {5.0f, 1.0f, 0.0f, 1.5f, 1.0f, 1.0f, 0.4f, 0.4f, 0.4f, 0.2f},   // dub
        {0.6f, 0.0f, 0.6f, 0.4f, 0.6f, 4.0f, 3.0f, 3.0f, 0.2f, 0.4f},   // ambient
        {0.6f, 0.4f, 0.0f, 1.5f, 5.0f, 1.0f, 0.6f, 1.5f, 0.4f, 0.2f},   // hip hop
        {1.0f, 1.5f, 0.6f, 4.0f, 3.0f, 1.0f, 0.4f, 1.0f, 1.0f, 0.2f},   // house
        {0.4f, 2.0f, 0.4f, 0.4f, 0.6f, 0.6f, 1.0f, 0.4f, 4.0f, 1.5f},   // electro
        {0.6f, 2.0f, 0.4f, 0.0f, 0.0f, 0.6f, 0.6f, 0.4f, 1.0f, 5.0f},   // industrial
    };
    float wk[kNumTonalArch];
    for (int i = 0; i < kNumTonalArch; ++i) wk[i] = w[clampStyle(st)][i];
    if (kind == 2) { wk[taTechStab] *= 0.1f; wk[taPadWarm] += 2; wk[taStrings] += 1.5f; wk[taPadGlass] += 1; }
    if (kind == 1) { wk[taPadWarm] *= 0.1f; wk[taStrings] *= 0.2f; wk[taTechStab] += 1.5f; }
    const int a = r.weighted(wk, kNumTonalArch);
    const Character c = character(st);
    std::vector<int> ch = voicing(st, r);
    // 0.41: inversions, open voicings and octave doubling
    if (r.chance(0.4f)) { const int inv = 1 + r.pick((int)ch.size() - 1); for (int i = 0; i < inv; ++i) ch[(size_t)i] += 12; }
    if (r.chance(0.3f) && ch.size() > 2) ch[1] += 12;
    if (r.chance(0.3f)) ch.push_back(ch[0] - 12);
    const double base = noteHz(root + 12 + (kind == 2 ? r.pick(2) * 12 : 12 + (r.chance(0.3f) ? 12 : 0)));
    const double beat = 60.0 / bpm;
    float dur = kind == 1 ? (float)(beat * r.range(0.15f, 0.6f)) : kind == 2 ? (float)(beat * (double)(std::vector<int>{4, 8, 8, 16}[(size_t)r.pick(4)])) : (float)(beat * r.range(1.0f, 4.0f));
    dur = std::min(dur, 8.0f) * (kind == 2 ? std::min(1.3f, c.len) : 1.0f);
    float atk = kind == 2 ? r.logr(0.2f, 1.8f) * c.len : 0.002f;
    int wave = 2; int voices = 1; float det = 0, pw = 0.5f, cut0 = r.logr(600, 3000), cutEnv = 0, decF = 0.3f, res = 0.9f, drive = 1.0f; int dType = 0;
    float fmIdx = 0, fmRatio = 1; bool organ = false, ep = false; float trem = 0, filtLfo = 0, chorus = 0;
    switch (a)
    {
        case taDubChord: wave = 2; voices = 2; det = r.range(0.002f, 0.007f); cut0 = r.logr(300, 1200); cutEnv = r.logr(300, 2500); decF = r.logr(0.05f, 0.3f); res = r.range(0.8f, 2.5f); break;
        case taTechStab: wave = r.pick(2) ? 2 : 3; voices = 2; det = r.range(0.002f, 0.012f); cut0 = r.logr(200, 800); cutEnv = r.logr(2000, 9000); decF = r.logr(0.03f, 0.15f); res = r.range(1.5f, 5.0f); drive = r.range(1.2f, 4); break;
        case taSuperSaw: wave = 2; voices = 5 + r.pick(3); det = r.range(0.006f, 0.025f); cut0 = r.logr(1200, 5000); cutEnv = kind == 2 ? 0 : r.logr(1500, 8000); decF = r.logr(0.08f, 0.5f); chorus = 0.5f; break;
        case taOrgan: organ = true; trem = r.range(0.0f, 0.3f); cut0 = 8000; break;
        case taEP: ep = true; fmIdx = r.range(0.5f, 3.0f); fmRatio = r.chance(0.7f) ? 1.0f : 14.0f; trem = r.range(0.1f, 0.5f); cut0 = r.logr(2500, 7000); break;
        case taPadWarm: wave = 2; voices = 3; det = r.range(0.004f, 0.014f); cut0 = r.logr(500, 2000); filtLfo = r.range(0.2f, 0.6f); chorus = 0.6f; break;
        case taPadGlass: fmIdx = r.range(1.0f, 5.0f); fmRatio = std::vector<float>{2.0f, 3.0f, 3.5f, 4.0f, 7.0f}[(size_t)r.pick(5)]; cut0 = 12000; chorus = 0.4f; break;
        case taStrings: wave = 3; voices = 3; det = r.range(0.003f, 0.01f); pw = r.range(0.2f, 0.45f); cut0 = r.logr(1500, 5000); filtLfo = r.range(0.1f, 0.3f); chorus = 0.7f; break;
        case taSquare: wave = 3; voices = 2; det = r.range(0.0f, 0.006f); pw = r.range(0.1f, 0.5f); cut0 = r.logr(800, 4000); cutEnv = kind == 2 ? 0 : r.logr(500, 4000); decF = r.logr(0.05f, 0.3f); res = r.range(0.8f, 2.5f); break;
        default: fmIdx = r.range(3.0f, 12.0f); fmRatio = r.range(1.1f, 4.7f); cut0 = r.logr(1500, 8000); drive = r.range(1.5f, 6); dType = r.pick(3); break;
    }
    if (kind == 2) { cutEnv = 0; }
    if (voices > 1 && r.chance(0.5f)) voices = std::max(1, voices + r.pick(3) - 1);   // 0.41: unison varies
    if (r.chance(0.3f)) res = std::max(res, r.range(1.5f, 4.0f));
    const float relT = kind == 2 ? r.logr(0.5f, 2.0f) : kind == 1 ? 0.03f : r.logr(0.08f, 0.4f);
    const int n = (int)(sr * (dur + relT + 0.05f));
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    struct V { Osc l, rr; double f; float dl; };
    std::vector<V> vs;
    for (int note : ch)
        for (int v = 0; v < voices; ++v)
        {
            V x; x.f = base * std::pow(2.0, note / 12.0); x.dl = voices > 1 ? det * ((float)v / (voices - 1) - 0.5f) * 2.0f : 0.0f;
            x.l.ph = r.uni(); x.rr.ph = r.uni(); vs.push_back(x);
        }
    std::vector<double> pmL(vs.size(), 0.0), pcL(vs.size(), 0.0);
    Svf fl, fr; const float lfoP = r.range(0.05f, 0.4f);
    const float norm = 1.0f / std::sqrt((float)vs.size());
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        float L = 0, R = 0;
        for (size_t k = 0; k < vs.size(); ++k)
        {
            V& x = vs[k];
            if (organ)
            {
                pcL[k] += x.f / sr;
                const double p = pcL[k];
                const float o = (float)(std::sin(kTwoPi * p) + 0.6 * std::sin(kTwoPi * p * 2) + 0.4 * std::sin(kTwoPi * p * 3) + 0.25 * std::sin(kTwoPi * p * 4) + 0.2 * std::sin(kTwoPi * p * 0.5));
                L += o * 0.4f; R += o * 0.4f;
            }
            else if (fmIdx > 0)
            {
                pcL[k] += x.f / sr; pmL[k] += x.f * fmRatio / sr;
                const float id = fmIdx * (ep ? dec(t, 0.4) : kind == 2 ? 1.0f - 0.5f * dec(t, atk + 0.5) : dec(t, 0.6));
                const float o = (float)std::sin(kTwoPi * pcL[k] + id * std::sin(kTwoPi * pmL[k]));
                L += o; R += o;
            }
            else
            {
                L += x.l.tick(wave, x.f * (1 + x.dl), sr, pw);
                R += x.rr.tick(wave, x.f * (1 - x.dl), sr, pw);
            }
        }
        L *= norm; R *= norm;
        if ((i & 15) == 0)
        {
            double cf = cut0 + cutEnv * dec(t, decF);
            if (filtLfo > 0) cf *= 1.0 + filtLfo * std::sin(kTwoPi * lfoP * t);
            fl.set(cf, res, sr); fr.set(cf * 1.02, res, sr);
        }
        L = fl.lp(L); R = fr.lp(R);
        if (trem > 0) { const float tm = 1.0f - trem * 0.5f * (1.0f + (float)std::sin(kTwoPi * 5.0 * t)); L *= tm; R *= (2.0f - tm) * 0.5f + 0.5f * tm; }
        float env = att(t, atk) * (float)std::min(1.0, std::max(0.0, (dur + relT - t) / relT));
        if (kind == 0) env *= ep ? dec(t, dur * 0.9, 0.8) : dec(t, dur * 0.8, 0.9);
        if (kind == 1) env *= dec(t, dur * 0.6, 1.3);
        s.l[(size_t)i] = shape(L * env * 1.5f, dType, drive); s.r[(size_t)i] = shape(R * env * 1.5f, dType, drive);
    }
    if (chorus > 0)
    {   // a short modulated delay, left and right in quadrature
        const size_t m = (size_t)(sr * 0.03);
        std::vector<float> bl(s.l), br(s.r);
        for (size_t i = m; i < s.l.size(); ++i)
        {
            const double t = i / sr;
            const double dl = sr * (0.012 + 0.004 * std::sin(kTwoPi * 0.6 * t)), dr = sr * (0.012 + 0.004 * std::cos(kTwoPi * 0.6 * t));
            const size_t il = i - std::min(m, (size_t)dl), ir = i - std::min(m, (size_t)dr);
            s.l[i] += chorus * 0.6f * bl[il]; s.r[i] += chorus * 0.6f * br[ir];
        }
    }
    Post p = stylePost(st, r, 0.5f, 0.7f, kind == 2 ? 1.2f : 1.0f);
    if (a == taDubChord) { p.echo = r.range(0.35f, 0.6f); p.echoSec = (float)(beat * (r.chance(0.6f) ? 0.75 : 0.5)); p.echoFb = r.range(0.45f, 0.75f); p.verb = std::max(p.verb, r.range(0.2f, 0.5f)); p.verbKind = r.chance(0.5f) ? 2 : 3; }
    if (a == taSuperSaw) { p.verb = std::max(p.verb, r.range(0.2f, 0.5f)); p.verbKind = r.chance(0.5f) ? 1 : 3; }
    if (kind == 2) { p.verb = std::max(p.verb, c.space * r.range(0.3f, 0.7f)); p.verbKind = 3; p.verbDecay = r.range(0.88f, 0.96f); }
    p.comp = 0; p.lowDb = r.range(-6, 0); p.lowHz = 200;
    applyPost(s, p, sr, r);
    static const char* nm[kNumTonalArch] = {"dub", "tech", "supersaw", "organ", "EP", "warm", "glass", "strings", "square", "metal"};
    static const char* kn[3] = {"Chord", "Stab", "Pad"};
    s.name = std::string(kn[kind]) + " " + nm[a];
    finish(s, kind == 2 ? -3.0f : -1.0f); s.level = kind == 2 ? 0.6f : 0.7f; s.gate = kind == 2; return s;
}

// ---------------------------------------------------------------- risers and effects
inline Sound riser(int st, Rng& r, double sr, int root, double bpm)
{
    const int a = r.pick(5);   // 0 noise sweep, 1 tonal sweep, 2 reverse reverb swell, 3 supersaw rise, 4 snare roll
    const double beat = 60.0 / bpm;
    const float dur = (float)(beat * (double)(std::vector<int>{4, 8, 8, 16}[(size_t)r.pick(4)]));
    const int n = (int)(sr * (dur + 0.05f));
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    Svf fl, fr; Osc o1, o2, o3; const double f0 = noteHz(root + 24), f1 = f0 * std::pow(2.0, r.pick(3) + 1);
    const float q = r.range(1.0f, 6.0f);
    Verb v; v.init(sr, 1.4f, 0.93f, 0.3f);
    std::vector<float> rev; if (a == 2) rev.assign((size_t)n, 0.0f);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr, u = std::min(1.0, t / dur);
        float L = 0, R = 0;
        switch (a)
        {
            case 0: if ((i & 15) == 0) { const double c = 150 * std::pow(80.0, u); fl.set(c, q, sr); fr.set(c * 1.05, q, sr); } L = fl.bp(r.noise()) * 2; R = fr.bp(r.noise()) * 2; break;
            case 1: { const double f = f0 * std::pow(f1 / f0, u * u); L = o1.tick(2, f, sr) * 0.6f; R = o2.tick(2, f * 1.007, sr) * 0.6f; if ((i & 15) == 0) { fl.set(300 * std::pow(40.0, u), 1.5, sr); fr.set(320 * std::pow(40.0, u), 1.5, sr); } L = fl.lp(L); R = fr.lp(R); break; }
            case 2: { const double tt = (n - i) / sr; const float hit = tt < 0.05 ? r.noise() * dec(tt, 0.01) : 0.0f; float wl, wr; v.tick(hit + o1.tick(0, f0 * 2, sr) * (tt < 0.3 ? dec(tt, 0.1) : 0.0f), wl, wr); rev[(size_t)i] = wl; L = wl; R = wr; break; }
            case 3: { for (int k = 0; k < 5; ++k) { const double f = f0 * std::pow(2.0, u * r.range(0.999f, 1.001f) * 1.0) * (1 + (k - 2) * 0.01); L += (float)(2 * std::fmod(f * t + k * 0.13, 1.0) - 1) * 0.25f; } R = L; if ((i & 15) == 0) { fl.set(400 * std::pow(30.0, u), 1.0, sr); fr.set(420 * std::pow(30.0, u), 1.0, sr); } L = fl.lp(L); R = fr.lp(R); break; }
            default: { const double rate = 4.0 / beat * (u < 0.5 ? 1 : u < 0.75 ? 2 : 4); const double ph = std::fmod(t * rate, 1.0); L = R = fl.bp(r.noise()) * 2 * dec(ph / rate, 0.03); if ((i & 63) == 0) fl.set(1500 + 3000 * u, 1.0, sr); break; }
        }
        const float env = a == 2 ? 1.0f : (float)(u * u) * (float)std::min(1.0, std::max(0.0, (dur + 0.05 - t) / 0.05));
        s.l[(size_t)i] = L * env; s.r[(size_t)i] = R * env;
    }
    if (a == 2) { std::reverse(s.l.begin(), s.l.end()); std::reverse(s.r.begin(), s.r.end()); }
    Post p = stylePost(st, r, 0.5f, 0.6f, 0.6f);
    p.comp = 0; p.lowDb = -3;
    applyPost(s, p, sr, r);
    static const char* nm[5] = {"Riser noise", "Riser tone", "Riser swell", "Riser saw", "Riser roll"};
    s.name = nm[a];
    finish(s, -2.0f); s.level = 0.6f; return s;
}

inline Sound fx(int st, Rng& r, double sr, int root, double bpm)
{
    static const float w[kNumStyles][8] = {   // zap, downlifter, impact, siren, laser, glitch, drop, vox-ish
        {1.5f, 1.0f, 1.0f, 0.5f, 1.0f, 1.5f, 1.0f, 1.0f}, {1.5f, 1.0f, 2.0f, 0.3f, 2.0f, 1.5f, 1.0f, 0.5f},
        {1.0f, 2.0f, 2.0f, 0.2f, 1.0f, 0.5f, 0.5f, 1.0f}, {1.5f, 1.0f, 2.0f, 0.5f, 1.5f, 1.5f, 1.0f, 0.5f},
        {0.6f, 0.6f, 0.6f, 5.0f, 1.0f, 0.4f, 0.4f, 0.6f}, {0.2f, 1.5f, 1.0f, 0.4f, 0.2f, 0.6f, 0.4f, 2.0f},
        {0.6f, 0.6f, 1.0f, 0.4f, 0.6f, 1.5f, 3.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 0.4f, 1.0f, 0.6f, 1.0f, 2.0f},
        {2.0f, 0.6f, 1.0f, 0.4f, 3.0f, 1.5f, 0.6f, 1.0f}, {1.0f, 1.0f, 2.0f, 0.4f, 1.0f, 3.0f, 1.0f, 0.6f}};
    const int a = r.weighted(w[clampStyle(st)], 8);
    const double beat = 60.0 / bpm;
    const float dur = a == 0 ? r.logr(0.08f, 0.4f) : a == 4 ? r.logr(0.2f, 0.8f) : a == 3 ? (float)(beat * 4) : a == 5 ? (float)(beat * r.range(1, 2)) : r.logr(0.8f, 3.0f);
    const int n = (int)(sr * (dur + 0.05f));
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    Osc o, o2; Svf f, g; double ph = 0;
    const double fa = r.logr(600, 4000), fb = r.logr(40, 140), lfo = r.range(2, 7), f0 = noteHz(root + 36);
    // glitch: random slices of a source sound repeated
    std::vector<float> src; if (a == 5) { src.resize((size_t)(sr * 0.25)); Osc q; for (size_t i = 0; i < src.size(); ++i) src[i] = q.tick(r.pick(4), fa * 0.25 * (1 + 0.5 * std::sin(i * 0.001)), sr) * (r.chance(0.002f) ? 0 : 1) + 0.3f * r.noise(); }
    size_t gs = 0, gl = 1000, gp = 0;
    const float formant[3] = {r.logr(300, 800), r.logr(900, 2200), r.logr(2300, 3200)};
    Svf fm1, fm2, fm3; fm1.set(formant[0], 8, sr); fm2.set(formant[1], 10, sr); fm3.set(formant[2], 12, sr);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr, u = std::min(1.0, t / dur);
        float v;
        switch (a)
        {
            case 0: ph += (fb + (fa - fb) * dec(t, 0.02 + 0.08 * u)) / sr; v = (float)std::sin(kTwoPi * ph) * (float)(1 - u); break;
            case 1: if ((i & 15) == 0) f.set(9000 * std::pow(0.01, u), 1.5, sr); v = f.bp(r.noise()) * 2.0f * (float)(1 - u); break;
            case 2: ph += (fb * 0.6 + 150 * dec(t, 0.08)) / sr; v = (float)std::sin(kTwoPi * ph) * dec(t, 0.8) + r.noise() * 0.7f * dec(t, 0.2); break;
            case 3: v = o.tick(2, fa * 0.4 * std::pow(2.0, 0.6 * std::sin(kTwoPi * lfo * t)), sr) * 0.6f * (float)std::min(1.0, (dur - t) / 0.3); break;
            case 4: ph += (fa * std::pow(0.03, u)) / sr; v = (ph - std::floor(ph) < 0.5 ? 0.6f : -0.6f) * (float)(1 - u); break;
            case 5: { if (gp >= gl) { gs = (size_t)r.pick((int)src.size() / 2); gl = (size_t)(sr * beat / (double)(std::vector<int>{2, 4, 8, 16}[(size_t)r.pick(4)])); gp = 0; } v = src[(gs + gp % std::max<size_t>(1, std::min(gl, src.size() / 2))) % src.size()]; ++gp; break; }
            case 6: { const double f = f0 * std::pow(0.02, u * u); ph += f / sr; v = shape((float)std::sin(kTwoPi * ph) * 1.5f, 0, 2.0f) * (float)(1 - u * u); break; }
            default: { const float x = o2.tick(2, f0 * 0.5 * (1 + 0.02 * std::sin(kTwoPi * 5 * t)), sr); v = (fm1.bp(x) + 0.7f * fm2.bp(x) + 0.4f * fm3.bp(x)) * 2.0f * att(t, 0.05) * (float)std::min(1.0, (dur - t) / 0.2); break; }
        }
        s.l[(size_t)i] = v; s.r[(size_t)i] = v;
    }
    Post p = stylePost(st, r, 0.8f, 0.8f, 1.0f);
    p.width = r.range(0.2f, 0.8f); p.comp = 0;
    if (a == 3 || st == syDub) { p.echo = std::max(p.echo, r.range(0.3f, 0.55f)); p.echoSec = (float)(beat * (r.chance(0.5f) ? 0.75 : 0.5)); p.echoFb = r.range(0.4f, 0.7f); }
    applyPost(s, p, sr, r);
    static const char* nm[8] = {"FX zap", "FX down", "FX impact", "FX siren", "FX laser", "FX glitch", "FX drop", "FX vox"};
    s.name = nm[a];
    finish(s, -2.0f); s.level = 0.6f; return s;
}

// ---------------------------------------------------------------- lead (0.54)
// a monophonic synth note of the kit's key (root, fifth or octave, two octaves up): saw / square / pulse, a resonant
// low-pass with its own envelope, a little vibrato after the attack
inline Sound lead(int st, Rng& r, double sr, int root, double bpm)
{
    (void)st;
    static const int iv[5] = {24, 31, 36, 27, 34};
    const double hz = noteHz(root + iv[r.pick(5)]);
    const float dur = (float)std::min(2.4, std::max(0.35, 60.0 / bpm * (double)std::vector<float>{0.5f, 1.0f, 1.5f, 2.0f}[(size_t)r.pick(4)]));
    const int wave = r.pick(3);   // 0 saw, 1 square, 2 pulse
    const float cut0 = r.logr(500, 1800), cutEnv = r.logr(1500, 7000), q = r.range(1.0f, 4.0f), decF = r.logr(0.08f, 0.5f);
    const float vib = r.range(0.0f, 0.012f), vibHz = r.range(4.5f, 6.5f), det = r.range(0.0f, 0.006f);
    const int n = (int)(sr * (dur + 0.25));
    Sound s = mono(n); s.r.assign((size_t)n, 0.0f);
    Svf fl, fr; double ph[2] = {0, 0.37};
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        const double v = 1.0 + vib * std::min(1.0, t / 0.3) * std::sin(2.0 * kPi * vibHz * t);
        float o[2];
        for (int c = 0; c < 2; ++c)
        {
            ph[c] += hz * v * (1.0 + (c ? det : -det)) / sr; ph[c] -= std::floor(ph[c]);
            const double p = ph[c];
            o[c] = wave == 0 ? (float)(2.0 * p - 1.0) : wave == 1 ? (p < 0.5 ? 1.0f : -1.0f) : (p < 0.25 ? 1.0f : -0.35f);
        }
        const float env = att(t, 0.004) * (float)std::min(1.0, std::max(0.0, (dur + 0.2 - t) / 0.2));
        if ((i & 7) == 0) { const double fc = cut0 + cutEnv * dec(t, decF); fl.set(fc, q, sr); fr.set(fc * 1.01, q, sr); }
        s.l[(size_t)i] = fl.lp(o[0]) * env; s.r[(size_t)i] = fr.lp(o[1]) * env;
    }
    finish(s, -2.0f); s.level = 0.6f; s.gate = true; s.name = wave == 0 ? "Lead Saw" : wave == 1 ? "Lead Square" : "Lead Pulse";
    return s;
}
