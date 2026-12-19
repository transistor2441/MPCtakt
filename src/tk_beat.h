// MPCtakt rhythm generator (0.42): one note line per pad, made from the style and the pad's instrument.
// A line has 16 steps per bar (16th notes), 1, 2 or 4 bars; each step holds a velocity (0 = no note) and a length in
// steps (for Gate pads: basses, pads, chords). Kicks are made first; basses, rumbles and some percussions are placed
// around them. The last bar of 2 and 4 bars gets fills. Pure functions, no allocation beyond the result.
#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "tk_synth.h"   // Type, Style, Rng

namespace tk { namespace beat {

using tk::syn::Rng;

constexpr int kStepsPerBar = 16, kMaxBars = 4, kMaxSteps = kStepsPerBar * kMaxBars;

struct Line
{
    uint8_t vel[kMaxSteps] = {};
    uint8_t len[kMaxSteps] = {};
    int bars = 1;
    bool any() const { for (int i = 0; i < bars * kStepsPerBar; ++i) if (vel[i]) return true; return false; }
};

// the instrument of a pad: its file name says it ("Kick", "BD", "hat open", "OH" ...), otherwise its GEN type
inline int guessType(const std::string& file, int genType)
{
    std::string n = file;
    const size_t sl = n.find_last_of('/'); if (sl != std::string::npos) n = n.substr(sl + 1);
    for (char& c : n) c = (char)std::tolower((unsigned char)c);
    auto has = [&](const char* w) { return n.find(w) != std::string::npos; };
    auto word = [&](const char* w) {   // a short token on its own ("bd", "oh", "sd")
        const size_t L = std::strlen(w);
        for (size_t p = n.find(w); p != std::string::npos; p = n.find(w, p + 1))
        {
            const bool a = p == 0 || !std::isalpha((unsigned char)n[p - 1]), b = p + L >= n.size() || !std::isalpha((unsigned char)n[p + L]);
            if (a && b) return true;
        }
        return false;
    };
    using namespace tk::syn;
    if (has("rumble")) return stRumble;
    if (has("kick") || word("bd") || has("bassdrum")) return stKick;
    if (has("snare") || word("sd")) return stSnare;
    if (has("clap") || word("cp")) return stClap;
    if ((has("hat") || word("hh")) && (has("open") || word("oh"))) return stHatO;
    if (word("oh")) return stHatO;
    if (has("hat") || word("hh") || word("ch") || has("closed")) return stHatC;
    if (has("rim")) return stRim;
    if (has("tom")) return stTom;
    if (has("ride")) return stRide;
    if (has("crash") || has("cymbal") || word("cy")) return stCrash;
    if (has("riser") || has("sweep") || has("uplift")) return stRiser;
    if (has("bass") || has("sub") || has("808") || has("reese"))
        return has("long") || has("sustain") || has("drone") ? stBassLong : stBassShort;
    if (has("chord")) return stChord;
    if (has("stab")) return stStab;
    if (word("pad") || has("strings") || has("drone")) return stPad;
    if (word("fx") || has("zap") || has("impact") || has("laser") || has("siren") || has("glitch")) return stFx;
    if (has("perc") || has("conga") || has("bongo") || has("shaker") || has("cowbell") || has("clave") || has("wood") || has("tamb")) return stPerc;
    return genType > 0 && genType < kNumTypes ? genType : stPerc;
}

// Euclidean rhythm: k hits spread over n steps, rotated by r
inline std::vector<bool> euclid(int k, int n, int r)
{
    std::vector<bool> v((size_t)n, false);
    for (int i = 0; i < n; ++i) v[(size_t)((i + r) % n)] = ((i * k) % n) < k;
    return v;
}

struct Ctx
{
    int style = 0, bars = 1; float density = 0.5f;
    const Line* kick = nullptr;   // the first kick line made (basses and rumbles avoid or follow it)
};

inline void put(Line& L, int step, int vel, int len = 1)
{
    if (step < 0 || step >= L.bars * kStepsPerBar) return;
    L.vel[step] = (uint8_t)std::min(127, std::max(1, vel)); L.len[step] = (uint8_t)std::max(1, std::min(64, len));
}
inline bool kickAt(const Ctx& c, int step) { return c.kick && c.kick->vel[step % (c.kick->bars * kStepsPerBar)] > 0; }

// one bar of a line (bar b of the pattern); "fill" = the last bar of 2 or 4
inline void bar(Line& L, int type, const Ctx& c, Rng& r, int b, bool fill, uint32_t barSeed)
{
    using namespace tk::syn;
    const int o = b * kStepsPerBar, st = clampStyle(c.style);
    const float d = c.density;
    Rng br(barSeed);   // for what must repeat from bar to bar, the same draws every bar
    auto acc = [&](int s, int base, int spread) { return base + (s % 4 == 0 ? spread : s % 2 == 0 ? spread / 3 : -spread / 3) + (int)r.range(-6, 6); };
    switch (type)
    {
        case stKick:
        {
            const bool four = st == syTechno || st == syHardtek || st == syTrance || st == syHouse || st == syIndustrial || (st == syDub && br.chance(0.5f));
            if (four)
            {
                for (int q = 0; q < 4; ++q) put(L, o + q * 4, 118 + (int)r.range(-4, 6));
                if (st != syTrance && br.chance(0.15f + 0.3f * d)) put(L, o + 14 + br.pick(2), 80);    // a ghost before the next bar
                if (st == syIndustrial && br.chance(0.5f)) put(L, o + 7, 95);
            }
            else if (st == syDnb) { put(L, o, 120); put(L, o + 10, 112); if (br.chance(0.3f + 0.4f * d)) put(L, o + 6 + 2 * br.pick(2), 90); if (br.chance(0.3f * d)) put(L, o + 13, 80); }
            else if (st == syHipHop) { put(L, o, 120); put(L, o + 10, 108); if (br.chance(0.6f)) put(L, o + 7, 96); if (br.chance(0.3f + 0.3f * d)) put(L, o + 3, 84); if (br.chance(0.25f * d)) put(L, o + 15, 80); }
            else if (st == syElectro) { put(L, o, 120); put(L, o + 6, 104); put(L, o + 10, 110); if (br.chance(0.5f)) put(L, o + 3, 92); if (br.chance(0.4f * d)) put(L, o + 13, 88); }
            else if (st == syDub) { put(L, o + 8, 118); if (br.chance(0.3f)) put(L, o, 96); }           // one drop
            else { put(L, o, 110); if (br.chance(0.5f + 0.4f * d)) put(L, o + 10, 90); }                  // ambient: sparse
            if (fill && (st == syDnb || st == syHipHop || st == syElectro) && r.chance(0.6f)) { put(L, o + 14, 96); put(L, o + 15, 84); }
            break;
        }
        case stSnare: case stClap:
        {
            const bool clap = type == stClap;
            if (st == syDub && !clap) put(L, o + 8, 100);                                                 // with the one-drop kick
            else if (st == syAmbient) { if (br.chance(0.7f)) put(L, o + 12, 80); }
            else if ((st == syTechno || st == syHardtek || st == syIndustrial) && clap && br.chance(0.15f)) { put(L, o + 4, 110); put(L, o + 12, 110); put(L, o + 14, 70); }
            else { put(L, o + 4, 112 + (int)r.range(-4, 6)); put(L, o + 12, 114 + (int)r.range(-4, 6)); }
            if (!clap && (st == syHipHop || st == syDnb || st == syHouse)) for (int s : {2, 7, 9, 15}) if (r.chance(0.2f * d + (st == syDnb ? 0.1f : 0.0f))) put(L, o + s, 38 + (int)r.range(0, 20));   // ghost notes
            if (fill && !clap && st != syAmbient) { const int from = st == syDnb || st == syHardtek ? 8 : 12; for (int s = from; s < 16; ++s) if (r.chance(0.55f + 0.3f * d)) put(L, o + s, 60 + (s - from) * 8); }
            break;
        }
        case stHatC:
        {
            const int mode = br.pick(3);   // 0 16ths, 1 8ths, 2 offbeat 8ths
            const float keep16 = 0.45f + 0.5f * d;
            for (int s = 0; s < 16; ++s)
            {
                bool on;
                if (st == syAmbient) on = s % 4 == 2 && r.chance(0.6f);
                else if (st == syDub) on = s % 4 == 2 || (s % 2 == 1 && r.chance(0.2f * d));
                else if (mode == 0 || st == syHardtek || st == syDnb) on = s % 2 == 0 || r.chance(keep16);
                else if (mode == 1) on = s % 2 == 0;
                else on = s % 4 == 2 || (s % 2 == 1 && r.chance(0.3f * d));
                if (on) put(L, o + s, acc(s, st == syHipHop ? 70 : 82, 22));
            }
            break;
        }
        case stHatO:
        {
            if (st == syTrance || st == syHouse || st == syTechno || st == syHardtek || st == syIndustrial) { for (int q = 0; q < 4; ++q) if (st != syIndustrial || r.chance(0.8f)) put(L, o + q * 4 + 2, 96); }
            else if (st == syHipHop) { if (br.chance(0.7f)) put(L, o + 14, 90); }
            else if (st == syDnb) { put(L, o + 6, 90); if (br.chance(0.5f)) put(L, o + 14, 84); }
            else if (st == syDub) { put(L, o + 4, 80); put(L, o + 12, 80); }
            else { if (br.chance(0.5f)) put(L, o + 6, 70); }
            break;
        }
        case stRide:
            for (int s = 0; s < 16; s += (st == syDnb || st == syHipHop ? 2 : 4)) put(L, o + s + (st == syTechno || st == syTrance ? 2 : 0), acc(s, 78, 14));
            break;
        case stCrash:
            if (b == 0) put(L, o, 110);
            if (fill && r.chance(0.3f)) put(L, o + 15, 90);
            break;
        case stRumble:
            for (int q = 0; q < 4; ++q) if (st != syDub || q % 2 == 0 || r.chance(0.5f)) put(L, o + q * 4, 108);   // on the beat, next to the kick
            break;
        case stBassShort:
        {
            const int mode = br.pick(4);
            for (int s = 0; s < 16; ++s)
            {
                bool on = false; int len = 1;
                switch (st)
                {
                    case syTrance: on = s % 4 == 2 || (mode == 0 && s % 4 != 0); break;                        // offbeat or rolling
                    case syHardtek: on = s % 4 != 0; break;                                                    // the gallop between kicks
                    case syTechno: case syIndustrial: on = mode < 2 ? (s % 4 != 0 && r.chance(0.45f + 0.4f * d)) : s % 4 == 2; break;
                    case syHouse: on = s == 2 || s == 6 || s == 10 || s == 14 || (r.chance(0.25f * d) && s % 2 == 1); break;
                    case syHipHop: on = kickAt(c, o + s) || (r.chance(0.15f * d) && s % 2 == 0); len = 2; break;
                    case syElectro: on = br.chance(0.5f) ? (s % 2 == 0 && r.chance(0.5f + 0.3f * d)) : kickAt(c, o + s) || s % 4 == 3; break;
                    case syDub: on = s == 0 || s == 3 || s == 6 || s == 10 || (s == 12 && r.chance(0.6f)) || (r.chance(0.12f * d)); len = 2; break;
                    case syDnb: on = s == 0 || (s == 10 && r.chance(0.7f)) || (r.chance(0.15f * d) && s % 2 == 0); len = 3; break;
                    default: on = s == 0 || (s == 8 && r.chance(0.5f)); len = 4; break;
                }
                if (on && (st == syTechno || st == syTrance || st == syHardtek) && kickAt(c, o + s)) on = false;   // around the kick
                if (on) put(L, o + s, acc(s, 96, 14), len);
            }
            break;
        }
        case stBassLong:
            put(L, o, 104, st == syDnb || st == syAmbient ? 16 : 14);
            if (st != syAmbient && st != syDnb && r.chance(0.4f)) { L.len[o] = 7; put(L, o + 8, 96, 7); }
            break;
        case stPad:
            if (b % 2 == 0 || c.bars == 1) put(L, o, 90, c.bars == 1 ? 16 : 32);
            break;
        case stChord: case stStab:
        {
            if (st == syDub) { if (type == stChord) { put(L, o + 4, 96, 1); put(L, o + 12, 96, 1); } else { put(L, o + 2 + br.pick(2), 100); if (br.chance(0.5f)) put(L, o + 10, 90); } }   // skank / dub chord
            else if (st == syHouse) { for (int s : {2, 6, 10, 14}) if (r.chance(0.6f + 0.3f * d)) put(L, o + s, 98, 2); }
            else if (st == syTrance) { for (int s = 0; s < 16; ++s) if (s % 4 != 1 && r.chance(0.55f + 0.3f * d)) put(L, o + s, s % 4 == 0 ? 110 : 88); }   // gated
            else if (st == syAmbient || st == syHipHop) { put(L, o, 92, type == stChord ? 8 : 2); if (st == syHipHop && br.chance(0.5f)) put(L, o + 10, 84, 4); }
            else { const std::vector<bool> e = euclid(2 + br.pick(3), 16, br.pick(16)); for (int s = 0; s < 16; ++s) if (e[(size_t)s]) put(L, o + s, 100, type == stChord ? 2 : 1); }
            break;
        }
        case stPerc: case stRim: case stTom:
        {
            if (type == stTom && !fill) { if (r.chance(0.2f * d)) put(L, o + 14, 90); break; }
            if (type == stTom) { for (int s = 10; s < 16; ++s) if (r.chance(0.6f)) put(L, o + s, 80 + (s - 10) * 6); break; }
            if (type == stRim && st == syDub) { put(L, o + 8, 100); break; }
            const int hits = std::max(2, (int)std::lround(3 + d * (st == syAmbient ? 2 : 6)) - (type == stRim ? 1 : 0));
            const std::vector<bool> e = euclid(hits, 16, br.pick(16));
            for (int s = 0; s < 16; ++s) if (e[(size_t)s] && r.chance(0.85f)) put(L, o + s, acc(s, 84, 16));
            break;
        }
        case stRiser:
            if (b == c.bars - 1 || c.bars == 1) put(L, o, 96, 16);
            break;
        case stFx:
            if ((b == 0 && r.chance(0.6f)) || (fill && r.chance(0.6f))) put(L, o + (fill ? 12 : 0), 96, 4);
            break;
        default: break;
    }
}

// a whole line: bar 1, then bars 2..n as variations of it (the last bar of 2 or 4 is a fill)
inline Line makeLine(int type, const Ctx& c, uint32_t seed)
{
    Line L; L.bars = std::min(std::max(c.bars, 1), kMaxBars);
    Rng r(seed * 2246822519u + 0x9e37u);
    const uint32_t barSeed = seed * 3266489917u + 7u;
    for (int b = 0; b < L.bars; ++b)
        bar(L, type, c, r, b, L.bars > 1 && b == L.bars - 1, barSeed);
    return L;
}

// the first bar as text, for the page: "x" accent, "o" note, "." rest (16 characters)
inline std::string lineText(const Line& L)
{
    std::string s;
    for (int i = 0; i < kStepsPerBar; ++i) s += L.vel[i] == 0 ? '.' : L.vel[i] >= 100 ? 'X' : 'o';
    return s;
}

// a type 0 Standard MIDI File: the lines as notes base + pad on MIDI channel 1, 96 ticks per quarter
inline bool writeMidi(const std::string& path, const Line* lines, const bool* use, int count, int base, double bpm, float swing)
{
    struct Ev { uint32_t t; uint8_t a, b, c; };
    std::vector<Ev> ev;
    const int bars = lines[0].bars;
    for (int k = 0; k < count; ++k)
    {
        if (!use[k]) continue;
        for (int i = 0; i < bars * kStepsPerBar; ++i)
        {
            if (!lines[k].vel[i]) continue;
            const uint32_t t = (uint32_t)(i * 24 + (i % 2 ? std::lround((swing - 0.5f) * 48.0f) : 0));
            const uint32_t len = (uint32_t)std::max(6, lines[k].len[i] * 24 - 4);
            const uint8_t note = (uint8_t)std::min(127, std::max(0, base + k));
            ev.push_back({t, 0x90, note, lines[k].vel[i]});
            ev.push_back({t + len, 0x80, note, 0});
        }
    }
    std::stable_sort(ev.begin(), ev.end(), [](const Ev& x, const Ev& y) { return x.t != y.t ? x.t < y.t : x.a < y.a; });
    std::vector<uint8_t> trk;
    auto vlq = [&](uint32_t v) { uint8_t b[5]; int n = 0; b[n++] = v & 0x7F; while (v >>= 7) b[n++] = 0x80 | (v & 0x7F); while (n) trk.push_back(b[--n]); };
    const uint32_t us = (uint32_t)std::lround(60000000.0 / std::max(20.0, bpm));
    vlq(0); trk.insert(trk.end(), {0xFF, 0x51, 0x03, (uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us});
    vlq(0); trk.insert(trk.end(), {0xFF, 0x58, 0x04, 4, 2, 24, 8});
    uint32_t now = 0;
    for (const Ev& e : ev) { vlq(e.t - now); now = e.t; trk.push_back(e.a); trk.push_back(e.b); trk.push_back(e.c); }
    const uint32_t end = (uint32_t)(bars * 16 * 24);
    vlq(end > now ? end - now : 0); trk.insert(trk.end(), {0xFF, 0x2F, 0x00});
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint8_t hdr[14] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96};
    const uint32_t n = (uint32_t)trk.size();
    const uint8_t th[8] = {'M', 'T', 'r', 'k', (uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n};
    bool ok = std::fwrite(hdr, 1, 14, f) == 14 && std::fwrite(th, 1, 8, f) == 8 && std::fwrite(trk.data(), 1, trk.size(), f) == trk.size();
    std::fclose(f);
    return ok;
}

}} // namespace tk::beat
