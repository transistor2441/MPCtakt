// tk_similar.h - 0.44: similar-sample search (after XO, Atlas, Sononym and Live 12's "swap to similar sample").
//
// Each sound of the indexed folders is analysed once (its first 2 s after the onset) into 66 numbers in 4 groups:
//   timbre  36  MFCC 1..12 of the attack (0-30 ms), the body (30-150 ms) and the tail (150 ms-1 s)
//   tone    14  brightness (spectral centroid) and noisiness (flatness) per zone, roll-off, 6 band levels, zero crossings
//   shape   12  length, attack time, decay to -20 dB, level at 8 times (10 ms .. 1.6 s), bursts (a clap's 3-4 hits)
//   pitch    4  pitch (YIN on a decimated copy), how tonal, pitch drop (a kick's sweep), lowest spectral peak
// A class (kick, snare, clap ...) comes from the file and folder names; sounds whose names say nothing get the class
// of their nearest named neighbours (the library labels itself), or a rule of thumb.
// Distance: each number is scaled by its spread over the library (median absolute deviation), each group averaged,
// groups weighted by the user (Timbre, Tone, Shape, Pitch). The pitch numbers count only as much as both sounds are
// pitched. Search = all sounds compared (66 numbers x 10 000 sounds: about a millisecond).
// The index lives in Content/Similar (index.bin, sources.json): files are analysed again only when their size or
// date changes; sounds of an unplugged drive stay in the index (offline) and come back with the drive.
// 0.53: folders.bin keeps each folder's date after a complete pass. The passes at start and every 30 s then only
// look at the folders: a folder whose date has not changed (no file added, removed or renamed in it) is not listed
// again, its files are taken as they were. SCAN lists every file again (a file changed in place, same name: only
// SCAN sees it); SCAN twice analyses everything again.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include "tk_blackbox.h"
#include <vector>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#endif
#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace tk { namespace sim {

constexpr double kPi = 3.14159265358979323846;
constexpr int kDim = 66;
constexpr int kG0 = 0, kG1 = 36, kG2 = 50, kG3 = 62;          // first number of each group
constexpr int kNumGroups = 4;                                // groups of the 66 numbers
constexpr int kNumW = 5;                                     // weights: the 4 groups + Length (0.45: the file's duration)
constexpr uint32_t kFeatVer = 1;                             // analysis version: a new one analyses everything again
constexpr double kHeadSec = 2.0;                             // analysed after the onset

// 0.45: voice (was "vocal"), and new types appended (the numbers stored in an index keep their meaning)
enum Cls { cKick = 0, cSnare, cClap, cHat, cOpenHat, cCymbal, cTom, cPerc, cBass, cTonal, cFx, cVocal, cLoop, cOther,
           cRim, cShaker, cCrash, cRide, c808, cRiser, cImpact, cTexture,
           cChord, cPadSnd, cLead, cKeys, cDrumLoop, cMusicLoop, kNumCls };   // 0.46: tonal and loop split
constexpr uint32_t kClsVer = 3;   // the rules from names: a new version sorts the index again (no new analysis)
inline const char* clsName(int c)
{
    static const char* n[kNumCls] = {"kick", "snare", "clap", "hat", "open hat", "cymbal", "tom", "perc", "bass", "tonal",
                                     "fx", "vocal", "loop", "other", "rim", "shaker", "crash", "ride", "808", "riser",
                                     "impact", "texture", "chord", "pad", "lead", "keys", "drum loop", "music loop"};
    return c >= 0 && c < kNumCls ? n[c] : "?";
}
// the general type a precise one belongs to (crash -> cymbal, 808 -> bass, riser -> fx ...), else itself
inline int clsParent(int c)
{
    switch (c) { case cCrash: case cRide: return cCymbal; case cRim: case cShaker: return cPerc; case c808: return cBass;
                 case cRiser: case cImpact: case cTexture: return cFx; case cOpenHat: return cHat;
                 case cChord: case cPadSnd: case cLead: case cKeys: return cTonal; case cDrumLoop: case cMusicLoop: return cLoop;
                 default: return c; }
}
// Same Type: the same type, its general type, or one of its precise types (a crash finds crashes and cymbals; a
// cymbal finds cymbals, crashes and rides; hats and open hats go together)
inline bool clsMatch(int ref, int c)
{
    if (ref < 0 || c == ref) return true;
    if (clsParent(ref) == c || clsParent(c) == ref) return true;
    return (ref == cHat && c == cOpenHat) || (ref == cOpenHat && c == cHat);
}
enum ClsSrc : uint8_t { csRule = 0, csName = 1, csLearnt = 2 };

inline bool isAudioName(const std::string& n)
{
    const size_t d = n.find_last_of('.'); if (d == std::string::npos || n.empty() || n[0] == '.') return false;
    std::string e = n.substr(d + 1); for (char& ch : e) ch = (char)std::tolower((unsigned char)ch);
    return e == "wav" || e == "aif" || e == "aiff" || e == "flac" || e == "mp3" || e == "ogg";
}

// ---- names -> class ---------------------------------------------------------------------------------------------------
// words of a name: split at anything but letters and digits, between a lower and an upper letter ("KickHard") and
// between letters and digits ("BD909", "hh01")
inline std::vector<std::string> words(const std::string& s)
{
    std::vector<std::string> w; std::string cur;
    auto push = [&] { if (!cur.empty()) { for (char& ch : cur) ch = (char)std::tolower((unsigned char)ch); w.push_back(cur); cur.clear(); } };
    for (size_t i = 0; i < s.size(); ++i)
    {
        const unsigned char ch = (unsigned char)s[i];
        if (!std::isalnum(ch)) { push(); continue; }
        if (!cur.empty())
        {
            const unsigned char p = (unsigned char)cur.back();
            if ((std::islower(p) && std::isupper(ch)) || (std::isalpha(p) && std::isdigit(ch)) || (std::isdigit(p) && std::isalpha(ch))) push();
        }
        cur += (char)ch;
    }
    push();
    return w;
}
// class from one name (file name without extension, or a folder name); -1 = says nothing
inline int clsOfName(const std::string& name)
{
    const std::vector<std::string> w = words(name);
    auto has = [&](std::initializer_list<const char*> keys) {
        for (const auto& x : w) for (const char* k : keys) if (x == k) return true;
        return false; };
    auto pre = [&](std::initializer_list<const char*> keys) {   // a word that starts with a key ("kicks", "snares", "hihats")
        for (const auto& x : w) for (const char* k : keys) { const size_t n = std::strlen(k); if (x.size() >= n && x.compare(0, n, k) == 0) return true; }
        return false; };
    std::string joined; for (const auto& x : w) joined += x;
    // 0.46: loops first ("Kick Loop 120bpm" is a loop): drum loops, music loops, else loop
    if (pre({"loop", "breakbeat"}) || has({"bpm", "break", "breaks"}))
    {
        if (pre({"drum", "break", "beat", "groove", "top", "perc", "kick", "snare", "hat", "hihat", "shaker", "tamb", "conga", "bongo", "fill", "kit"}))
            return cDrumLoop;
        if (pre({"chord", "melod", "music", "bass", "synth", "key", "piano", "rhodes", "organ", "guitar", "gtr", "string", "pad", "lead",
                 "arp", "pluck", "brass", "horn", "vocal", "vox", "sample", "keys", "bell", "flute", "sax"}))
            return cMusicLoop;
        return cLoop;
    }
    // the most specific first: "open hat" before "hat", "kick" before "808", "rim" before "snare"
    if (has({"oh", "ohh", "ohat", "hho"}) || joined.find("openhat") != std::string::npos || joined.find("openhh") != std::string::npos
        || (has({"open"}) && pre({"hat", "hh", "hihat"}))) return cOpenHat;
    if (pre({"kick", "kik", "kck", "bassdrum", "bdrum"}) || has({"bd", "bds", "kd"})) return cKick;
    if (pre({"rim", "sidestick", "crossstick"}) || has({"rs", "stick"})) return cRim;
    if (pre({"snare", "snr"}) || has({"sd", "sn", "sds"})) return cSnare;
    if (pre({"clap", "clp", "handclap"}) || has({"cp"})) return cClap;
    if (pre({"hihat", "hat", "chh", "closedhat"}) || has({"hh", "ch", "chat", "hats"})) return cHat;
    if (pre({"crash", "splash", "china"}) || has({"cr"})) return cCrash;
    if (pre({"ride"}) || has({"rd"})) return cRide;
    if (pre({"cymbal", "cym"}) || has({"cy"})) return cCymbal;
    if (pre({"tom"}) || has({"lt", "mt", "ht", "toms", "floortom"})) return cTom;
    if (pre({"shaker", "shake", "tamb", "maraca", "cabasa", "egg"})) return cShaker;
    if (pre({"perc", "conga", "bongo", "cowbell", "clave", "woodblock", "block", "snap", "triangle", "guiro", "timbal",
             "agogo", "click", "tick", "knock", "fing"}) || has({"cb", "wood"}))
        return cPerc;
    if (pre({"vox", "vocal", "voice", "chant", "shout", "acapella", "spoken", "phrase", "adlib", "speech", "talk", "choir", "sing"}) || has({"vx"}))
        return cVocal;
    if (pre({"riser", "rise", "sweep", "whoosh", "uplift", "downlift", "buildup", "build", "fall"})) return cRiser;
    if (pre({"impact", "boom", "slam", "thud", "drop", "hit"})) return cImpact;
    if (pre({"texture", "atmo", "ambien", "drone", "field", "foley", "noise"})) return cTexture;
    if (pre({"fx", "sfx", "reverse", "rev", "glitch", "zap", "laser"})) return cFx;
    if (pre({"loop", "break", "groove", "beat", "fill"}) || has({"bpm"})) return cLoop;
    if (pre({"808"})) return c808;
    if (pre({"bass", "sub", "reese"})) return cBass;
    // 0.46: tonal in four, else tonal
    if (pre({"chord", "chrd", "stab"})) return cChord;
    if (pre({"key", "piano", "rhodes", "epiano", "organ", "bell", "wurli", "clavinet", "mallet", "marimba", "vibra"})) return cKeys;
    if (pre({"pad", "string"})) return cPadSnd;
    if (pre({"lead", "pluck", "arp", "synth", "brass", "seq"})) return cLead;
    if (pre({"tonal", "melod", "guitar", "gtr", "note", "instrument"})) return cTonal;
    return -1;
}
// class from a path: the file's name, then its folder, then the folder above (a "Kicks" folder labels its files)
inline int clsOfPath(const std::string& path)
{
    std::string p = path;
    for (int level = 0; level < 3; ++level)
    {
        const size_t s = p.find_last_of('/');
        std::string n = s == std::string::npos ? p : p.substr(s + 1);
        if (level == 0) { const size_t d = n.find_last_of('.'); if (d != std::string::npos) n = n.substr(0, d); }
        const int c = clsOfName(n);
        if (c >= 0) return c;
        if (s == std::string::npos || s == 0) break;
        p = p.substr(0, s);
    }
    return -1;
}

// ---- reading the head of a file -------------------------------------------------------------------------------------
// A WAV is read up to maxSec only (the SDK's reader takes the whole file: a long loop on an SD card is slow).
// Other formats (and WAVs this reader does not know) go through the plugin's decoders, given as a function.
struct Audio { double sr = 44100.0; std::vector<float> mono; double totalSec = -1.0; };   // totalSec: the whole file (WAV header)
using DecodeFn = std::function<bool(const std::string& path, double maxSec, Audio& out)>;

inline bool readWavHead(const std::string& path, double maxSec, Audio& out)
{
    FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false;
    auto u16 = [](const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); };
    auto u32 = [&](const uint8_t* p) { return u16(p) | (u16(p + 2) << 16); };
    uint8_t h[12];
    if (std::fread(h, 1, 12, f) != 12 || std::memcmp(h, "RIFF", 4) != 0 || std::memcmp(h + 8, "WAVE", 4) != 0) { std::fclose(f); return false; }
    int fmt = 0, ch = 0, bits = 0; uint32_t rate = 0; bool gotFmt = false;
    for (int guard = 0; guard < 64; ++guard)
    {
        uint8_t c[8];
        if (std::fread(c, 1, 8, f) != 8) break;
        const uint32_t len = u32(c + 4);
        if (std::memcmp(c, "fmt ", 4) == 0)
        {
            uint8_t b[40] = {}; const size_t n = std::min<uint32_t>(len, 40);
            if (std::fread(b, 1, n, f) != n) break;
            fmt = (int)u16(b); ch = (int)u16(b + 2); rate = u32(b + 4); bits = (int)u16(b + 14);
            if (fmt == 0xFFFE && n >= 26) fmt = (int)u16(b + 24);   // extensible: the sub-format's first 2 bytes
            gotFmt = true;
            if (len > n) std::fseek(f, (long)(len - n), SEEK_CUR);
            if (len & 1) std::fseek(f, 1, SEEK_CUR);
            continue;
        }
        if (std::memcmp(c, "data", 4) == 0)
        {
            if (!gotFmt || ch < 1 || ch > 8 || rate < 4000 || rate > 400000 || !(fmt == 1 || fmt == 3)) break;
            const int bytes = bits / 8;
            if (!(fmt == 1 && (bytes == 1 || bytes == 2 || bytes == 3 || bytes == 4)) && !(fmt == 3 && (bytes == 4 || bytes == 8))) break;
            size_t frames = len / ((size_t)bytes * (size_t)ch);
            frames = std::min(frames, (size_t)(maxSec * rate));
            std::vector<uint8_t> d(frames * (size_t)bytes * (size_t)ch);
            const size_t got = std::fread(d.data(), 1, d.size(), f);
            frames = got / ((size_t)bytes * (size_t)ch);
            std::fclose(f);
            out.totalSec = (double)(len / ((size_t)bytes * (size_t)ch)) / (double)rate;
            out.sr = rate; out.mono.assign(frames, 0.0f);
            const float g = 1.0f / (float)ch;
            for (size_t i = 0; i < frames; ++i)
            {
                float s = 0.0f;
                for (int k = 0; k < ch; ++k)
                {
                    const uint8_t* p = &d[(i * (size_t)ch + (size_t)k) * (size_t)bytes];
                    float v;
                    if (fmt == 3) { if (bytes == 4) { float x; std::memcpy(&x, p, 4); v = x; } else { double x; std::memcpy(&x, p, 8); v = (float)x; } }
                    else if (bytes == 1) v = ((float)p[0] - 128.0f) / 128.0f;
                    else if (bytes == 2) v = (float)(int16_t)u16(p) / 32768.0f;
                    else if (bytes == 3) { int32_t x = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8; v = (float)x / 8388608.0f; }
                    else v = (float)(int32_t)u32(p) / 2147483648.0f;
                    s += v;
                }
                out.mono[i] = std::isfinite(s) ? s * g : 0.0f;
            }
            return frames > 0;
        }
        if (std::fseek(f, (long)(len + (len & 1)), SEEK_CUR) != 0) break;
    }
    std::fclose(f);
    return false;
}

// the duration of a whole file from its header (0.45), without decoding it: WAV, AIFF, FLAC, OGG; MP3 from its
// first frame's bit rate (exact for constant bit rates). -1 when it cannot be told.
inline double fileSecOf(const std::string& path)
{
    FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return -1.0;
    uint8_t h[4096]; const size_t n = std::fread(h, 1, sizeof h, f);
    std::fseek(f, 0, SEEK_END); const long size = std::ftell(f);
    auto be32 = [](const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; };
    auto le32 = [](const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; };
    double sec = -1.0;
    if (n >= 12 && std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WAVE", 4) == 0)
    {
        Audio a; std::fclose(f); f = nullptr;
        if (readWavHead(path, 0.001, a)) sec = a.totalSec;
    }
    else if (n >= 12 && std::memcmp(h, "FORM", 4) == 0 && (std::memcmp(h + 8, "AIFF", 4) == 0 || std::memcmp(h + 8, "AIFC", 4) == 0))
    {
        for (size_t p = 12; p + 26 <= n;)
        {
            const uint32_t len = be32(h + p + 4);
            if (std::memcmp(h + p, "COMM", 4) == 0)
            {
                const uint32_t frames = be32(h + p + 10);
                const uint8_t* e = h + p + 16;   // 80-bit IEEE extended sample rate
                const int ex = ((e[0] & 0x7F) << 8 | e[1]) - 16383;
                uint64_t m = 0; for (int i = 0; i < 8; ++i) m = m << 8 | e[2 + i];
                const double rate = std::ldexp((double)m, ex - 63);
                if (rate > 1000.0) sec = frames / rate;
                break;
            }
            p += 8 + len + (len & 1);
        }
    }
    else if (n >= 42 && std::memcmp(h, "fLaC", 4) == 0)
    {
        const uint8_t* si = h + 8;   // STREAMINFO: rate 20 bits, channels 3, bits 5, total samples 36
        const uint32_t rate = (uint32_t)si[10] << 12 | (uint32_t)si[11] << 4 | si[12] >> 4;
        const uint64_t total = (uint64_t)(si[13] & 0x0F) << 32 | be32(si + 14);
        if (rate > 0 && total > 0) sec = (double)total / rate;
    }
    else if (n >= 64 && std::memcmp(h, "OggS", 4) == 0)
    {
        uint32_t rate = 0;
        for (size_t p = 0; p + 16 <= n; ++p) if (std::memcmp(h + p, "\x01vorbis", 7) == 0) { rate = le32(h + p + 12); break; }
        const long back = std::min<long>(size, 65536);
        std::vector<uint8_t> t((size_t)back);
        std::fseek(f, size - back, SEEK_SET);
        const size_t got = std::fread(t.data(), 1, t.size(), f);
        for (size_t p = got >= 14 ? got - 14 : 0; p-- > 0;)
            if (std::memcmp(&t[p], "OggS", 4) == 0)
            {
                uint64_t g = 0; for (int i = 7; i >= 0; --i) g = g << 8 | t[p + 6 + (size_t)i];
                if (rate > 0 && g > 0 && g < (1ull << 48)) sec = (double)g / rate;
                break;
            }
    }
    else if (n >= 16)
    {   // MP3: skip an ID3v2 tag, read the first frame header
        size_t p = 0;
        if (std::memcmp(h, "ID3", 3) == 0) p = 10 + ((size_t)(h[6] & 0x7F) << 21 | (size_t)(h[7] & 0x7F) << 14 | (size_t)(h[8] & 0x7F) << 7 | (h[9] & 0x7F));
        uint8_t b[4] = {};
        if (p + 4 <= n) std::memcpy(b, h + p, 4);
        else { std::fseek(f, (long)p, SEEK_SET); if (std::fread(b, 1, 4, f) != 4) b[0] = 0; }
        if (b[0] == 0xFF && (b[1] & 0xE0) == 0xE0)
        {
            static const int br1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};   // MPEG1 layer 3
            static const int br2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};      // MPEG2 / 2.5
            const bool v1 = (b[1] & 0x18) == 0x18;
            const int kbps = (v1 ? br1 : br2)[b[2] >> 4];
            if (kbps > 0 && size > (long)p) sec = (double)(size - (long)p) * 8.0 / (kbps * 1000.0);
        }
    }
    if (f) std::fclose(f);
    return sec > 0.0 && sec < 36000.0 ? sec : -1.0;
}

// ---- analysis ----------------------------------------------------------------------------------------------------------
struct Feat { float v[kDim] = {}; float dur = 0.0f; uint8_t cls = cOther, src = csRule; uint8_t ok = 0; float fileSec = -1.0f; };
// the length compared (0.45): log2 of the file's duration; a sound whose file could not be measured counts with its
// head (cut at 2 s: at least that long)
inline float lenOf(const Feat& f) { return (float)std::log2(std::max(0.01, f.fileSec > 0.0f ? (double)f.fileSec : (double)f.dur)); }

class Analyzer
{
public:
    // 66 numbers of a sound (mono, any rate). false: silent or too short to say anything
    bool analyze(const Audio& a, Feat& out)
    {
        out = Feat();
        const double sr = a.sr;
        const std::vector<float>& x = a.mono;
        if (x.size() < (size_t)(0.004 * sr)) return false;
        setup(sr);
        // 1 ms RMS envelope over the whole head
        const int blk = std::max(1, (int)std::lround(sr * 0.001));
        const int nb = (int)(x.size() / (size_t)blk);
        if (nb < 4) return false;
        env_.assign((size_t)nb, 0.0f);
        float peak = 0.0f; int peakAt = 0;
        for (int b = 0; b < nb; ++b)
        {
            double s = 0.0; for (int i = 0; i < blk; ++i) { const float v = x[(size_t)b * (size_t)blk + (size_t)i]; s += (double)v * v; }
            env_[(size_t)b] = (float)std::sqrt(s / blk);
            if (env_[(size_t)b] > peak) { peak = env_[(size_t)b]; peakAt = b; }
        }
        if (peak < 1e-5f) return false;   // -100 dBFS: silence
        const float thOn = peak * 0.0158f;  // -36 dB
        int on = 0; while (on < peakAt && env_[(size_t)on] < thOn) ++on;
        const int endB = std::min(nb, on + (int)(kHeadSec * 1000.0));
        int last = on; const float th40 = peak * 0.01f;   // -40 dB
        for (int b = on; b < endB; ++b) if (env_[(size_t)b] >= th40) last = b;
        // the file may go on past the head: then the length is "at least the head"
        const double durMs = std::max(1.0, (double)(last - on + 1));
        out.dur = (float)(durMs / 1000.0);
        int dec20 = peakAt; while (dec20 < endB && env_[(size_t)dec20] >= peak * 0.1f) ++dec20;
        const size_t s0 = (size_t)on * (size_t)blk;
        float* v = out.v;
        // ---- frames: centre at onset + N/2 + k * hop
        std::vector<double> zw(3, 0.0);
        double mf[3][12] = {}, cen[3] = {}, fla[3] = {}, roll = 0.0, rollW = 0.0, zcr = 0.0, zcrW = 0.0;
        double band[6] = {}, bandW = 0.0;
        for (size_t st = s0; st + (size_t)N_ <= x.size(); st += (size_t)hop_)
        {
            const double cMs = ((double)(st - s0) + 0.5 * N_) * 1000.0 / sr;
            if (cMs > 1000.0) break;
            const int z = cMs < 30.0 ? 0 : cMs < 150.0 ? 1 : 2;
            double e = 0.0;
            for (int i = 0; i < N_; ++i) { re_[(size_t)i] = x[st + (size_t)i] * win_[(size_t)i]; im_[(size_t)i] = 0.0; }
            fft(re_, im_);
            double sumP = 0.0, sumFP = 0.0, sumLogP = 0.0; int nFl = 0;
            for (int b = 1; b <= N_ / 2; ++b)
            {
                const double p = re_[(size_t)b] * re_[(size_t)b] + im_[(size_t)b] * im_[(size_t)b];
                pw_[(size_t)b] = p; e += p;
                const double f = b * sr / N_;
                sumP += p; sumFP += f * p;
                if (f >= 100.0 && f <= 16000.0) { sumLogP += std::log(p + 1e-14); ++nFl; }
            }
            if (e < 1e-12) continue;
            const double w = std::sqrt(e);   // weight: louder frames count more, without the attack taking everything
            // mel energies, log, MFCC 1..12
            for (int m = 0; m < kMel; ++m)
            {
                double s = 0.0; for (const auto& t : mel_[(size_t)m]) s += t.second * pw_[(size_t)t.first];
                lm_[(size_t)m] = std::log10(s + 1e-12);
            }
            for (int c = 1; c <= 12; ++c)
            {
                double s = 0.0; for (int m = 0; m < kMel; ++m) s += lm_[(size_t)m] * dct_[(size_t)c][(size_t)m];
                mf[z][c - 1] += w * s;
            }
            const double centroid = sumFP / std::max(sumP, 1e-20);
            cen[z] += w * std::log2(std::max(centroid, 20.0) / 1000.0);
            const double am = sumP / (N_ / 2), gm = nFl ? std::exp(sumLogP / nFl) : 0.0;
            fla[z] += w * std::log10(std::max(gm / std::max(am, 1e-20), 1e-6));
            zw[(size_t)z] += w;
            if (z == 1 || (z == 0 && rollW == 0.0))
            {
                double acc = 0.0; int rb = N_ / 2;
                for (int b = 1; b <= N_ / 2; ++b) { acc += pw_[(size_t)b]; if (acc >= 0.85 * sumP) { rb = b; break; } }
                roll += w * std::log2(std::max(rb * sr / N_, 20.0) / 1000.0); rollW += w;
                int zc = 0; for (int i = 1; i < N_; ++i) zc += (x[st + (size_t)i] >= 0.0f) != (x[st + (size_t)i - 1] >= 0.0f);
                zcr += w * (double)zc / N_; zcrW += w;
            }
            static const double edges[7] = {0, 100, 300, 1000, 3000, 8000, 1e9};
            for (int b = 1; b <= N_ / 2; ++b)
            {
                const double f = b * sr / N_; int k = 0; while (k < 5 && f >= edges[k + 1]) ++k;
                band[k] += pw_[(size_t)b] * w / e;
            }
            bandW += w;
        }
        if (zw[0] + zw[1] + zw[2] <= 0.0) return false;
        // a zone without frames (a very short sound) takes the one before it (or after it, for the attack)
        for (int z = 0; z < 3; ++z)
        {
            if (zw[(size_t)z] > 0.0) continue;
            int src = z > 0 && zw[(size_t)z - 1] > 0.0 ? z - 1 : (z == 0 && zw[1] > 0.0 ? 1 : (zw[0] > 0.0 ? 0 : 1));
            if (zw[(size_t)src] <= 0.0) src = zw[2] > 0.0 ? 2 : src;
            for (int c = 0; c < 12; ++c) mf[z][c] = mf[src][c] / zw[(size_t)src];
            cen[z] = cen[src] / zw[(size_t)src]; fla[z] = fla[src] / zw[(size_t)src];
            zw[(size_t)z] = -1.0;   // already divided
        }
        for (int z = 0; z < 3; ++z)
        {
            const double d = zw[(size_t)z] > 0.0 ? zw[(size_t)z] : 1.0;
            for (int c = 0; c < 12; ++c) v[kG0 + z * 12 + c] = (float)(mf[z][c] / d);
            v[kG1 + z] = (float)(cen[z] / d);
            v[kG1 + 3 + z] = (float)(fla[z] / d);
        }
        v[kG1 + 6] = (float)(rollW > 0 ? roll / rollW : 0.0);
        for (int k = 0; k < 6; ++k) v[kG1 + 7 + k] = (float)std::log10(std::max(band[k] / std::max(bandW, 1e-20), 1e-5));
        v[kG1 + 13] = (float)(zcrW > 0 ? zcr / zcrW : 0.0);
        // ---- shape
        v[kG2 + 0] = (float)std::log2(durMs);
        v[kG2 + 1] = (float)std::log2(1.0 + (peakAt - on));
        v[kG2 + 2] = (float)std::log2(1.0 + (dec20 - peakAt));
        static const int tMs[8] = {10, 25, 50, 100, 200, 400, 800, 1600};
        for (int k = 0; k < 8; ++k)
        {
            const int b0 = on + tMs[k] - tMs[k] / 8, b1 = on + tMs[k] + tMs[k] / 8;
            float m = 0.0f; for (int b = std::max(0, b0); b <= b1 && b < nb; ++b) m = std::max(m, env_[(size_t)b]);
            v[kG2 + 3 + k] = (float)std::max(-60.0, 20.0 * std::log10(std::max(m / peak, 1e-6f)));
        }
        {   // bursts in the first 80 ms (a clap: 3 or 4 hits 10 ms apart): on a 3 ms average, a new hit = the level
            // doubles after falling below half of the hit before
            // on the first difference of the signal (highs): a bass's waveform makes no false hits
            const int nh = std::min(nb, on + 82);
            hf_.assign((size_t)std::max(0, nh - on), 0.0f);
            float hpk = 0.0f;
            for (int bb = on; bb < nh; ++bb)
            {
                double s = 0.0;
                for (int i = 0; i < blk; ++i) { const size_t k = (size_t)bb * (size_t)blk + (size_t)i; const float d = k ? x[k] - x[k - 1] : 0.0f; s += (double)d * d; }
                hf_[(size_t)(bb - on)] = (float)std::sqrt(s / blk); hpk = std::max(hpk, hf_[(size_t)(bb - on)]);
            }
            int n = 1; bool falling = false; float mx = 0.0f, dip = 0.0f;
            for (int b = 1; b + 1 < (int)hf_.size(); ++b)
            {
                const float e = (hf_[(size_t)b - 1] + hf_[(size_t)b] + hf_[(size_t)b + 1]) / 3.0f;
                const float peak = hpk;
                if (!falling) { mx = std::max(mx, e); if (e < 0.5f * mx) { falling = true; dip = e; } }
                else
                {
                    dip = std::min(dip, e);
                    if (e > 2.0f * dip && e > 0.25f * peak) { ++n; falling = false; mx = e; }
                }
            }
            v[kG2 + 11] = (float)std::min(n, 6);
        }
        // ---- pitch: YIN on a copy decimated to about 11 kHz
        const int dec = std::max(1, (int)std::lround(sr / 11025.0));
        const double dsr = sr / dec;
        auto segment = [&](double fromMs, double toMs, std::vector<float>& o) {
            o.clear();
            const size_t a0 = s0 + (size_t)(fromMs * sr / 1000.0), a1 = std::min(x.size(), s0 + (size_t)(toMs * sr / 1000.0));
            for (size_t i = a0; i + (size_t)dec <= a1; i += (size_t)dec) { float s = 0.0f; for (int k = 0; k < dec; ++k) s += x[i + (size_t)k]; o.push_back(s / dec); }
        };
        double conf1 = 0.0, conf2 = 0.0;
        segment(30.0, 300.0, seg_); const double f0 = yin(seg_, dsr, conf1);
        segment(5.0, 45.0, seg_); const double fA = yin(seg_, dsr, conf2);
        v[kG3 + 0] = (float)(f0 > 0 ? std::log2(f0 / 100.0) : 0.0);
        v[kG3 + 1] = (float)conf1;
        v[kG3 + 2] = (float)(f0 > 0 && fA > 0 && conf2 > 0.3 ? std::max(-24.0, std::min(24.0, 12.0 * std::log2(fA / f0))) : 0.0);
        v[kG3 + 3] = (float)std::log2(lowPeak(x, s0, sr) / 100.0);
        out.ok = 1;
        return true;
    }

    // rule of thumb for a sound whose name says nothing and which has no named neighbours
    static int ruleClass(const Feat& f)
    {
        // thresholds from the medians of 356 real one-shots (808, Linn, acoustic kits ...) and the generator's sounds
        const float* v = f.v;
        const double cenB = 1000.0 * std::pow(2.0, v[kG1 + 1]), lowPk = 100.0 * std::pow(2.0, v[kG3 + 3]);
        const double flat = v[kG1 + 4], conf = v[kG3 + 1], drop = v[kG3 + 2], zcr = v[kG1 + 13];
        const double at1600 = v[kG2 + 10], dur = f.dur;
        const int bursts = (int)v[kG2 + 11];
        const double lowShare = std::pow(10.0, v[kG1 + 7]) + std::pow(10.0, v[kG1 + 8]);
        if (dur >= 1.9 && at1600 > -18.0) return cLoop;
        if (lowShare >= 0.6 && cenB < 400.0)
        {
            if (drop > 3.0) return cKick;
            if (lowPk < 85.0) return drop < 1.0 && conf > 0.95 && dur > 0.2 ? cBass : cKick;
            if (lowPk < 260.0) return drop > 0.8 ? cTom : conf > 0.95 && dur > 0.25 ? cBass : cPerc;
            return cPerc;
        }
        if (bursts >= 3 && flat > -1.6 && cenB > 800.0) return cClap;
        if (zcr > 0.2 && lowShare < 0.4 && cenB > 3000.0) return dur < 0.3 ? cHat : dur < 1.0 ? cOpenHat : cCymbal;
        if (cenB > 6000.0 && flat > -1.0) return dur < 0.3 ? cHat : dur < 1.0 ? cOpenHat : cCymbal;
        if (flat > -1.2 && cenB > 1200.0 && dur < 1.0) return cSnare;
        if (conf > 0.9 && dur >= 0.1) return lowPk < 120.0 && cenB < 500.0 ? cBass : cTonal;
        if (dur >= 1.2) return cFx;
        return cPerc;
    }

private:
    static constexpr int kMel = 40;
    int N_ = 0, hop_ = 0; double sr_ = 0.0;
    std::vector<double> win_, re_, im_, pw_, lm_;
    std::vector<std::vector<std::pair<int, double>>> mel_;
    std::vector<std::vector<double>> dct_;
    std::vector<float> env_, seg_, hf_;
    std::vector<double> big_re_, big_im_;

    void setup(double sr)
    {
        if (sr == sr_) return;
        sr_ = sr;
        N_ = 1; while (N_ < sr * 0.0232 * 0.75) N_ <<= 1;   // about 23 ms: 1024 at 44.1 / 48 kHz
        hop_ = N_ / 2;
        win_.resize((size_t)N_); re_.assign((size_t)N_, 0.0); im_.assign((size_t)N_, 0.0); pw_.assign((size_t)N_ / 2 + 1, 0.0);
        for (int i = 0; i < N_; ++i) win_[(size_t)i] = 0.5 - 0.5 * std::cos(2.0 * kPi * i / (N_ - 1));
        lm_.assign(kMel, 0.0);
        auto hz2mel = [](double f) { return 2595.0 * std::log10(1.0 + f / 700.0); };
        auto mel2hz = [](double m) { return 700.0 * (std::pow(10.0, m / 2595.0) - 1.0); };
        const double lo = hz2mel(40.0), hi = hz2mel(std::min(16000.0, sr * 0.5));
        mel_.assign(kMel, {});
        for (int m = 0; m < kMel; ++m)
        {
            const double f0 = mel2hz(lo + (hi - lo) * m / (kMel + 1)), f1 = mel2hz(lo + (hi - lo) * (m + 1) / (kMel + 1)), f2 = mel2hz(lo + (hi - lo) * (m + 2) / (kMel + 1));
            for (int b = 1; b <= N_ / 2; ++b)
            {
                const double f = b * sr / N_;
                const double w = f < f0 || f > f2 ? 0.0 : f <= f1 ? (f - f0) / std::max(f1 - f0, 1e-9) : (f2 - f) / std::max(f2 - f1, 1e-9);
                if (w > 0.0) mel_[(size_t)m].push_back({b, w});
            }
            if (mel_[(size_t)m].empty())   // a band narrower than a bin: the nearest bin
                mel_[(size_t)m].push_back({std::max(1, std::min(N_ / 2, (int)std::lround(f1 * N_ / sr))), 1.0});
        }
        dct_.assign(13, std::vector<double>(kMel));
        for (int c = 0; c < 13; ++c) for (int m = 0; m < kMel; ++m) dct_[(size_t)c][(size_t)m] = std::sqrt(2.0 / kMel) * std::cos(kPi * c * (m + 0.5) / kMel);
    }
    static void fft(std::vector<double>& re, std::vector<double>& im)
    {
        const size_t n = re.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit;
            if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        }
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const double a = -2.0 * kPi / (double)len; const double wr = std::cos(a), wi = std::sin(a);
            for (size_t i = 0; i < n; i += len)
            {
                double cr = 1.0, ci = 0.0;
                for (size_t k = 0; k < len / 2; ++k)
                {
                    const size_t p = i + k, q = p + len / 2;
                    const double tr = re[q] * cr - im[q] * ci, ti = re[q] * ci + im[q] * cr;
                    re[q] = re[p] - tr; im[q] = im[p] - ti; re[p] += tr; im[p] += ti;
                    const double nr = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = nr;
                }
            }
        }
    }
    // YIN (de Cheveigné & Kawahara), 40..1000 Hz; conf = 1 - aperiodicity (0 = noise, 1 = a clean tone)
    static double yin(const std::vector<float>& s, double sr, double& conf)
    {
        conf = 0.0;
        const int tauMin = std::max(2, (int)(sr / 1000.0)), tauMax = (int)(sr / 40.0);
        const int W = std::min((int)s.size() - tauMax - 1, (int)(sr * 0.06));
        if (W < tauMax / 2 || W < 32) return 0.0;
        double e0 = 0.0; for (int i = 0; i < W; ++i) e0 += (double)s[(size_t)i] * s[(size_t)i];
        if (e0 < 1e-9) return 0.0;
        std::vector<double> d((size_t)tauMax + 1, 0.0);
        double run = 0.0; int best = -1; double bestV = 1e9;
        for (int tau = 1; tau <= tauMax; ++tau)
        {
            double acc = 0.0;
            for (int i = 0; i < W; ++i) { const double df = (double)s[(size_t)i] - s[(size_t)i + (size_t)tau]; acc += df * df; }
            run += acc;
            d[(size_t)tau] = run > 0.0 ? acc * tau / run : 1.0;   // cumulative mean normalised difference
        }
        for (int tau = tauMin; tau < tauMax; ++tau)
            if (d[(size_t)tau] < 0.15) { while (tau + 1 < tauMax && d[(size_t)tau + 1] < d[(size_t)tau]) ++tau; best = tau; bestV = d[(size_t)tau]; break; }
        if (best < 0)
            for (int tau = tauMin; tau < tauMax; ++tau) if (d[(size_t)tau] < bestV) { bestV = d[(size_t)tau]; best = tau; }
        if (best <= 0) return 0.0;
        double t = best;
        if (best > 1 && best < tauMax)
        {
            const double a = d[(size_t)best - 1], b = d[(size_t)best], c = d[(size_t)best + 1], den = a - 2 * b + c;
            if (std::fabs(den) > 1e-12) t = best + 0.5 * (a - c) / den;
        }
        conf = std::max(0.0, std::min(1.0, 1.0 - bestV));
        return sr / t;
    }
    // the strongest spectral peak below 1 kHz in 30..300 ms (one 8192- or 16384-point FFT: a few Hz per bin)
    double lowPeak(const std::vector<float>& x, size_t s0, double sr)
    {
        int n = 1; while (n < sr * 0.17) n <<= 1;
        big_re_.assign((size_t)n, 0.0); big_im_.assign((size_t)n, 0.0);
        const size_t a0 = s0 + (size_t)(0.03 * sr), a1 = std::min(x.size(), s0 + (size_t)(0.3 * sr));
        if (a1 <= a0 + 64) return 100.0;
        const size_t len = std::min((size_t)n, a1 - a0);
        for (size_t i = 0; i < len; ++i) big_re_[i] = x[a0 + i] * (0.5 - 0.5 * std::cos(2.0 * kPi * (double)i / (double)(len - 1)));
        fft(big_re_, big_im_);
        int best = 1; double bv = -1.0;
        const int bmax = std::min(n / 2 - 1, (int)(1000.0 * n / sr));
        for (int b = std::max(1, (int)(25.0 * n / sr)); b <= bmax; ++b)
        {
            const double p = big_re_[(size_t)b] * big_re_[(size_t)b] + big_im_[(size_t)b] * big_im_[(size_t)b];
            if (p > bv) { bv = p; best = b; }
        }
        return std::max(20.0, best * sr / n);
    }
};

// ---- the library: folders, index, search ----------------------------------------------------------------------------
struct Source { std::string path; bool on = true; int count = 0; bool mounted = true; int folders = 0; };   // folders: the subfolders found by the last scan
struct Entry { std::string path; uint64_t size = 0; int64_t mtime = 0; Feat f; uint8_t nameCls = 255; bool learnt = false, lenTried = false; };   // learnt: its neighbours voted
struct Hit { int entry = -1; float dist = 0.0f, match = 0.0f; };
struct Query { Feat f; std::string path; uint64_t size = 0; };
struct Options
{
    float w[kNumW] = {1.0f, 0.7f, 0.7f, 0.4f, 0.5f};   // Timbre, Tone, Shape, Pitch, Length
    int cls = -1;            // -1: all types
    int perFolder = 3;       // 0: no limit
    int limit = 96;
};

inline bool fileStat(const std::string& p, uint64_t& size, int64_t& mtime, bool& dir)
{
    struct stat st;
    if (::stat(p.c_str(), &st) != 0) return false;
    dir = S_ISDIR(st.st_mode); size = (uint64_t)st.st_size; mtime = (int64_t)st.st_mtime;
    return true;
}
// 0.53: a folder's date, to the nanosecond where the system has it
inline bool dirStamp(const std::string& p, int64_t& stamp)
{
    struct stat st;
    if (::stat(p.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
#if defined(__APPLE__)
    stamp = (int64_t)st.st_mtimespec.tv_sec * 1000000000LL + (int64_t)st.st_mtimespec.tv_nsec;
#elif defined(_WIN32)
    stamp = (int64_t)st.st_mtime * 1000000000LL;
#else
    stamp = (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
#endif
    return true;
}
constexpr size_t kMaxFiles = 1000000;   // 0.53 (was 200 000)
inline std::string parentDir(const std::string& p) { const size_t s = p.find_last_of('/'); return s == std::string::npos || s == 0 ? std::string() : p.substr(0, s); }
inline std::string baseOf(const std::string& p) { const size_t s = p.find_last_of('/'); return s == std::string::npos ? p : p.substr(s + 1); }
inline bool under(const std::string& path, const std::string& root)
{
    return path.size() > root.size() && path.compare(0, root.size(), root) == 0 && path[root.size()] == '/';
}

class Library
{
public:
    using ListFn = std::function<std::vector<std::string>(const std::string&)>;   // names in a folder
    ~Library() { stop(); }

    // folder = Content/Similar; decode = the plugin's decoders (non-WAV files); list = folder listing
    void start(const std::string& folder, DecodeFn decode, ListFn list, std::function<bool()> busy)
    {
        folder_ = folder; decode_ = std::move(decode); list_ = std::move(list); busy_ = std::move(busy);
        loadSources();   // the index is read by the thread (tens of MB for a big library)
        running_ = true;
        thread_ = std::thread([this] { run(); });
    }
    void stop()
    {
        if (!running_.exchange(false)) return;
        { std::lock_guard<std::mutex> l(cvMx_); }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    // full: analyse everything again; deep (0.53, SCAN): list every file again, not only the folders that changed
    void requestScan(bool full = false, bool deep = false)
    {
        { std::lock_guard<std::mutex> l(cvMx_); scanAsked_ = true; fullAsked_ = fullAsked_ || full; deepAsked_ = deepAsked_ || deep; }
        cv_.notify_all();
    }
    void pause(bool p) { paused_.store(p); cv_.notify_all(); }
    bool paused() const { return paused_.load(); }

    // ---- folders
    std::vector<Source> sources() const { std::lock_guard<std::mutex> l(mx_); return sources_; }
    // add a folder (a folder already covered by another one is refused; one that covers others takes their place)
    std::string addSource(const std::string& path)
    {
        std::string msg;
        {
            std::lock_guard<std::mutex> l(mx_);
            for (const auto& s : sources_)
            {
                if (s.path == path) return "already in the library";
                if (under(path, s.path)) return "already in, with " + baseOf(s.path) + " (subfolders included)";
            }
            int merged = 0;
            for (size_t k = 0; k < sources_.size();) if (under(sources_[k].path, path)) { sources_.erase(sources_.begin() + (long)k); ++merged; } else ++k;
            if (sources_.size() >= 32) return "32 folders at most";
            sources_.push_back({path, true, 0, true});
            std::sort(sources_.begin(), sources_.end(), [](const Source& a, const Source& b) { return a.path < b.path; });
            msg = merged ? "added with its subfolders (takes in " + std::to_string(merged) + " folders)" : "added with its subfolders: analysing";
            dirty_ = true;
        }
        saveSources(); requestScan();
        return msg;
    }
    std::string removeSource(const std::string& path)
    {
        int dropped = 0;
        {
            std::lock_guard<std::mutex> l(mx_);
            auto it = std::find_if(sources_.begin(), sources_.end(), [&](const Source& s) { return s.path == path; });
            if (it == sources_.end()) return "not in the library";
            sources_.erase(it);
            std::vector<Entry> keep; keep.reserve(entries_.size());
            for (auto& e : entries_) { if (coveredLocked(e.path)) keep.push_back(std::move(e)); else ++dropped; }
            entries_.swap(keep); reindexLocked(); statsDirty_ = true; ++gen_; recountLocked();
        }
        saveSources(); saveIndex();
        return "removed (" + std::to_string(dropped) + " sounds)";
    }
    void setSourceOn(const std::string& path, bool on)
    {
        { std::lock_guard<std::mutex> l(mx_); for (auto& s : sources_) if (s.path == path) s.on = on; ++gen_; }
        saveSources(); if (on) requestScan();
    }

    // ---- status
    struct Status { int sounds = 0, active = 0, offline = 0, todo = 0, done = 0, listed = 0, folders = 0; bool scanning = false, waiting = false, learning = false, lengths = false, quick = false;
                    double etaSec = -1.0, busySec = 0.0; std::string current;     // etaSec: time left (-1 = not known yet)
                    int lastFiles = 0; double lastSec = 0.0, lastWall = 0.0; int64_t lastWhen = 0;   // the last pass that analysed files
                    double elapsed() const { return busySec; } };
    Status status() const { std::lock_guard<std::mutex> l(mx_); return st_; }
    uint64_t generation() const { std::lock_guard<std::mutex> l(mx_); return gen_; }

    // ---- query side (the plugin's worker thread)
    // the features of a file: from the index when it is there and unchanged, else analysed now (and remembered)
    bool featuresOf(const std::string& path, Query& q)
    {
        uint64_t size = 0; int64_t mt = 0; bool dir = false;
        if (!fileStat(path, size, mt, dir) || dir) return false;
        q.path = path; q.size = size;
        {
            std::lock_guard<std::mutex> l(mx_);
            auto it = byPath_.find(path);
            if (it != byPath_.end() && entries_[(size_t)it->second].size == size && entries_[(size_t)it->second].mtime == mt && entries_[(size_t)it->second].f.ok)
            { q.f = entries_[(size_t)it->second].f; return true; }
            for (const auto& c : cache_) if (c.first == path && c.second.first == size) { q.f = c.second.second; return true; }
        }
        Audio a; Feat f;
        if (!read(path, a) || !qAn_.analyze(a, f)) return false;
        f.fileSec = (float)(a.totalSec > 0.0 ? a.totalSec : fileSecOf(path));
        classify(path, f);
        q.f = f;
        std::lock_guard<std::mutex> l(mx_);
        cache_.push_back({path, {size, f}}); if (cache_.size() > 64) cache_.erase(cache_.begin());
        return true;
    }
    // nearest sounds of the active folders, closest first
    std::vector<Hit> search(const Query& q, const Options& o)
    {
        std::lock_guard<std::mutex> l(mx_);
        statsLocked();
        std::vector<Hit> all;
        if (entries_.empty()) return all;
        std::vector<char> act(entries_.size(), 0);
        activeLocked(act);
        all.reserve(entries_.size());
        const std::string qBase = baseOf(q.path);
        std::vector<float> ds; ds.reserve(entries_.size());
        for (size_t k = 0; k < entries_.size(); ++k)
        {
            const Entry& e = entries_[k];
            if (!act[k] || !e.f.ok || e.path == q.path) continue;
            const float d = (float)distLocked(q.f, e.f, o.w);
            ds.push_back(d);
            if (o.cls >= 0 && !clsMatch(o.cls, e.f.cls)) continue;
            if (e.size == q.size && baseOf(e.path) == qBase) continue;   // the same file in another folder
            all.push_back({(int)k, d, 0.0f});
        }
        if (all.empty()) return all;
        // match %: 100 = the same sound, 0 = as far as a typical sound of the library (the median distance, all types)
        std::nth_element(ds.begin(), ds.begin() + (long)ds.size() / 2, ds.end());
        const float ref = std::max(ds[ds.size() / 2], 1e-3f);
        std::sort(all.begin(), all.end(), [](const Hit& a, const Hit& b) { return a.dist < b.dist; });
        std::vector<Hit> out; std::unordered_map<std::string, int> perDir;
        float lastD = -1.0f; uint64_t lastSize = 0;
        for (const auto& h : all)
        {
            const Entry& e = entries_[(size_t)h.entry];
            if (lastD >= 0.0f && std::fabs(h.dist - lastD) < 1e-4f && e.size == lastSize) continue;   // a copy of the one before
            if (o.perFolder > 0 && ++perDir[parentDir(e.path)] > o.perFolder) continue;
            Hit x = h; x.match = 100.0f * std::max(0.0f, 1.0f - h.dist / ref);
            out.push_back(x); lastD = h.dist; lastSize = e.size;
            if ((int)out.size() >= o.limit) break;
        }
        return out;
    }
    // 0.54: RANDOM: the analysed sounds of the active folders of a type (loose: its general and precise types too)
    std::vector<std::string> ofClass(int cls, bool loose)
    {
        std::lock_guard<std::mutex> l(mx_);
        std::vector<std::string> out;
        if (entries_.empty()) return out;
        std::vector<char> act(entries_.size(), 0);
        activeLocked(act);
        for (size_t k = 0; k < entries_.size(); ++k)
        {
            const Entry& e = entries_[k];
            if (!act[k] || !e.f.ok) continue;
            if (e.f.cls == cls || (loose && clsMatch(cls, e.f.cls))) out.push_back(e.path);
        }
        return out;
    }
    std::string pathOf(int entry) const { std::lock_guard<std::mutex> l(mx_); return entry >= 0 && entry < (int)entries_.size() ? entries_[(size_t)entry].path : std::string(); }
    int clsOfFile(const std::string& path) const   // 0.50: the type of an indexed file (from its name or learnt), else -1
    {
        std::lock_guard<std::mutex> l(mx_);
        auto it = byPath_.find(path);
        return it != byPath_.end() && entries_[(size_t)it->second].f.ok ? entries_[(size_t)it->second].f.cls : -1;
    }
    // 0.50.2: the same without waiting: false when the library is busy (loading, learning); the caller retries later
    bool clsOfFileTry(const std::string& path, int& cls) const
    {
        std::unique_lock<std::mutex> l(mx_, std::try_to_lock);
        if (!l.owns_lock()) return false;
        auto it = byPath_.find(path);
        cls = it != byPath_.end() && entries_[(size_t)it->second].f.ok ? entries_[(size_t)it->second].f.cls : -1;
        return true;
    }
    int clsOf(int entry) const { std::lock_guard<std::mutex> l(mx_); return entry >= 0 && entry < (int)entries_.size() ? entries_[(size_t)entry].f.cls : -1; }
    int srcOf(int entry) const { std::lock_guard<std::mutex> l(mx_); return entry >= 0 && entry < (int)entries_.size() ? entries_[(size_t)entry].f.src : -1; }

    // the class of a sound outside the index: its name, else its named neighbours, else the rule
    void classify(const std::string& path, Feat& f)
    {
        const int c = clsOfPath(path);
        if (c >= 0) { f.cls = (uint8_t)c; f.src = csName; return; }
        std::lock_guard<std::mutex> l(mx_);
        statsLocked();
        int lc = learnLocked(f);
        if (lc >= 0) { f.cls = (uint8_t)lc; f.src = csLearnt; }
        else { f.cls = (uint8_t)Analyzer::ruleClass(f); f.src = csRule; }
    }

    // tests
    size_t sizeForTest() const { std::lock_guard<std::mutex> l(mx_); return entries_.size(); }
    bool quickReadyForTest() const { std::lock_guard<std::mutex> l(mx_); return snapOk_; }   // 0.53
    size_t foldersForTest() const { std::lock_guard<std::mutex> l(mx_); return dirSnap_.size(); }
    bool idleForTest() const { std::lock_guard<std::mutex> l(mx_); return !st_.scanning && !scanAsked_; }

private:
    std::string folder_;
    DecodeFn decode_; ListFn list_; std::function<bool()> busy_;
    mutable std::mutex mx_;
    std::vector<Source> sources_;
    std::vector<Entry> entries_;
    std::unordered_map<std::string, int> byPath_;
    std::vector<std::pair<std::string, std::pair<uint64_t, Feat>>> cache_;
    std::vector<std::pair<std::string, bool>> mountCache_;
    float med_[kDim] = {}, scale_[kDim] = {}, scaleLen_ = 1.5f;
    bool statsDirty_ = true, dirty_ = false;
    uint64_t gen_ = 1;
    Status st_;
    std::thread thread_;
    std::chrono::steady_clock::time_point scanT0_{};
    std::atomic<bool> running_{false}, paused_{false};
    std::mutex cvMx_; std::condition_variable cv_;
    bool scanAsked_ = true, fullAsked_ = false, deepAsked_ = false;   // a first (incremental) pass at start
    std::unordered_map<std::string, int64_t> dirSnap_;   // 0.53: the folders' dates of the last complete pass (under mx_)
    bool snapOk_ = false, snapDirty_ = false;
    Analyzer scanAn_, qAn_;
    // labelled sounds kept for learning (indices into entries_), rebuilt with the statistics
    std::vector<int> labelled_;
    size_t learntWith_ = 0, namedAll_ = 0;   // how many named sounds the last vote had; how many there are

    bool read(const std::string& path, Audio& a)
    {
        const size_t d = path.find_last_of('.');
        std::string e = d == std::string::npos ? std::string() : path.substr(d + 1);
        for (char& ch : e) ch = (char)std::tolower((unsigned char)ch);
        const double sec = kHeadSec + 1.0;   // leading silence
        if (e == "wav" && readWavHead(path, sec, a)) return true;
        return decode_ && decode_(path, sec, a) && !a.mono.empty();
    }
    bool coveredLocked(const std::string& p) const { for (const auto& s : sources_) if (under(p, s.path)) return true; return false; }
    void reindexLocked() { byPath_.clear(); for (size_t k = 0; k < entries_.size(); ++k) byPath_[entries_[k].path] = (int)k; }
    bool mountedLocked(const std::string& root)
    {
        uint64_t s; int64_t m; bool d = false;
        return fileStat(root, s, m, d) && d;
    }
    void activeLocked(std::vector<char>& act)
    {
        std::vector<std::string> roots;
        for (const auto& s : sources_) if (s.on && s.mounted) roots.push_back(s.path);
        for (size_t k = 0; k < entries_.size(); ++k)
            for (const auto& r : roots) if (under(entries_[k].path, r)) { act[k] = 1; break; }
    }
    void recountLocked()
    {
        int active = 0, offline = 0;
        for (auto& s : sources_) { s.count = 0; s.mounted = mountedLocked(s.path); }
        for (const auto& e : entries_)
            for (auto& s : sources_)
                if (under(e.path, s.path)) { ++s.count; if (!s.mounted) ++offline; else if (s.on) ++active; break; }
        st_.sounds = (int)entries_.size(); st_.active = active; st_.offline = offline;
    }
    // per number: the median and the spread (1.4826 x median absolute deviation) over the library
    void statsLocked()
    {
        if (!statsDirty_) return;
        statsDirty_ = false;
        const size_t n = entries_.size();
        std::vector<float> col; col.reserve(n);
        for (int d = 0; d < kDim; ++d)
        {
            col.clear();
            for (const auto& e : entries_) if (e.f.ok) col.push_back(e.f.v[d]);
            float med = defaultMed(d), sc = defaultScale(d);
            if (col.size() >= 24)
            {
                std::nth_element(col.begin(), col.begin() + (long)col.size() / 2, col.end()); med = col[col.size() / 2];
                for (float& x : col) x = std::fabs(x - med);
                std::nth_element(col.begin(), col.begin() + (long)col.size() / 2, col.end());
                sc = std::max(1.4826f * col[col.size() / 2], 0.25f * defaultScale(d));
            }
            med_[d] = med; scale_[d] = sc;
        }
        {   // Length: the spread of log2(duration)
            col.clear();
            for (const auto& e : entries_) if (e.f.ok) col.push_back(lenOf(e.f));
            scaleLen_ = 1.5f;
            if (col.size() >= 24)
            {
                std::nth_element(col.begin(), col.begin() + (long)col.size() / 2, col.end()); const float med = col[col.size() / 2];
                for (float& x : col) x = std::fabs(x - med);
                std::nth_element(col.begin(), col.begin() + (long)col.size() / 2, col.end());
                scaleLen_ = std::max(1.4826f * col[col.size() / 2], 0.5f);
            }
        }
        labelled_.clear();
        for (size_t k = 0; k < n; ++k) if (entries_[k].f.ok && entries_[k].f.src == csName) labelled_.push_back((int)k);
        namedAll_ = labelled_.size();
        if (labelled_.size() > 1500)   // enough to vote (and 100 000 sounds x 1500 stay a few seconds): every n-th one
        {
            std::vector<int> l; const double step = (double)labelled_.size() / 1500.0;
            for (int i = 0; i < 1500; ++i) l.push_back(labelled_[(size_t)(i * step)]);
            labelled_.swap(l);
        }
    }
    // spreads used while the library is small (from 380 sounds of the generator and a few packs)
    static float defaultScale(int d)
    {
        if (d < kG1) return d % 12 == 0 ? 0.6f : 0.25f;
        if (d < kG1 + 3) return 0.9f;
        if (d < kG1 + 6) return 0.5f;
        if (d == kG1 + 6) return 1.0f;
        if (d < kG1 + 13) return 0.7f;
        if (d == kG1 + 13) return 0.08f;
        if (d == kG2) return 1.2f;
        if (d == kG2 + 1) return 1.0f;
        if (d == kG2 + 2) return 1.3f;
        if (d < kG2 + 11) return 12.0f;
        if (d == kG2 + 11) return 0.6f;
        if (d == kG3) return 1.2f;
        if (d == kG3 + 1) return 0.25f;
        if (d == kG3 + 2) return 4.0f;
        return 1.0f;
    }
    static float defaultMed(int) { return 0.0f; }
    double distLocked(const Feat& a, const Feat& b, const float* w) const
    {
        static const int g0[kNumGroups + 1] = {kG0, kG1, kG2, kG3, kDim};
        // pitch: the pitch and the drop count as much as both sounds are pitched; the lowest peak always counts
        const double pitched = std::min(a.v[kG3 + 1], b.v[kG3 + 1]);
        double total = 0.0;
        for (int g = 0; g < kNumGroups; ++g)
        {
            if (w[g] <= 0.0f) continue;
            double s = 0.0, n = 0.0;
            for (int d = g0[g]; d < g0[g + 1]; ++d)
            {
                double wd = 1.0;
                if (d == kG3 || d == kG3 + 2) wd = pitched * pitched;
                double z = (a.v[d] - b.v[d]) / scale_[d];
                z = std::max(-4.0, std::min(4.0, z));
                s += wd * z * z; n += wd;
            }
            if (n > 0.0) total += w[g] * s / n;
        }
        if (w[4] > 0.0f)   // 0.45: Length
        {
            const double z = std::max(-4.0, std::min(4.0, (double)(lenOf(a) - lenOf(b)) / scaleLen_));
            total += w[4] * z * z;
        }
        return std::sqrt(total);
    }
    // a vote of the 9 nearest named sounds; -1 when there are too few or they disagree
    int learnLocked(const Feat& f) const
    {
        if (labelled_.size() < 24) return -1;
        static const float wl[kNumW] = {1.0f, 0.8f, 0.8f, 0.3f, 0.4f};
        constexpr int K = 9;
        std::pair<double, int> best[K]; int nb = 0;
        for (int idx : labelled_)
        {
            const double d = distLocked(f, entries_[(size_t)idx].f, wl);
            if (nb < K) { best[nb++] = {d, idx}; std::sort(best, best + nb); }
            else if (d < best[K - 1].first) { best[K - 1] = {d, idx}; std::sort(best, best + K); }
        }
        double votes[kNumCls] = {}, tot = 0.0;
        for (int i = 0; i < nb; ++i) { const double v = 1.0 / (0.05 + best[i].first); votes[entries_[(size_t)best[i].second].f.cls] += v; tot += v; }
        int c = 0; for (int k = 1; k < kNumCls; ++k) if (votes[k] > votes[c]) c = k;
        return tot > 0.0 && votes[c] / tot >= 0.55 ? c : -1;
    }

    // ---- the scanning thread
    void run()
    {
#if defined(__linux__)
        setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 15);   // below the audio and the plugin's worker
#endif
        loadIndex();
        {
            const bool folders = loadFolders();
            std::lock_guard<std::mutex> l(mx_);
            bool older = false; for (const auto& e : entries_) if (e.mtime == -1) { older = true; break; }   // to analyse again: list them
            snapOk_ = folders && !entries_.empty() && !older;
        }
        while (running_.load())
        {
            bool full = false, deep = false;
            {
                std::unique_lock<std::mutex> l(cvMx_);
                cv_.wait_for(l, std::chrono::seconds(30), [this] { return !running_.load() || scanAsked_; });
                if (!running_.load()) break;
                if (!scanAsked_) { scanAsked_ = true; continue; }   // every 30 s: look again (a drive plugged in)
                scanAsked_ = false; full = fullAsked_; fullAsked_ = false; deep = deepAsked_; deepAsked_ = false;
            }
            scan(full, deep);
        }
    }
    bool waitIdle()   // while the transport runs (or Pause): wait; false = stop
    {
        bool waited = false;
        while (running_.load() && (paused_.load() || (busy_ && busy_())))
        {
            if (!waited) { std::lock_guard<std::mutex> l(mx_); st_.waiting = true; waited = true; }
            std::unique_lock<std::mutex> l(cvMx_); cv_.wait_for(l, std::chrono::milliseconds(250));
        }
        if (waited) { std::lock_guard<std::mutex> l(mx_); st_.waiting = false; }
        return running_.load();
    }
    using Stamps = std::unordered_map<std::string, int64_t>;
    void walk(const std::string& dir, int depth, std::vector<std::string>& out, int& folders, Stamps& stamps)
    {
        if (depth > 16 || out.size() >= kMaxFiles || !running_.load()) return;
        int64_t ds; if (dirStamp(dir, ds)) stamps[dir] = ds;   // taken before the listing: a file added meanwhile changes it
        for (const std::string& n : list_(dir))
        {
            if (n.empty() || n[0] == '.') continue;
            const std::string p = dir + "/" + n;
            if (isAudioName(n)) { out.push_back(p); continue; }
            uint64_t s; int64_t m; bool d = false;
            if (fileStat(p, s, m, d) && d) { ++folders; walk(p, depth + 1, out, folders, stamps); }
        }
        std::lock_guard<std::mutex> l(mx_); st_.listed = (int)out.size(); st_.folders = folders;
    }
    // 0.53: the same, but a folder whose date is the one of the last complete pass is not listed: its files are taken
    // as they were (trusted); its subfolders (known from that pass) are looked at the same way
    void walkQuick(const std::string& dir, int depth, std::vector<std::string>& out, int& folders, const Stamps& old,
                   const std::unordered_map<std::string, std::vector<std::string>>& kids, Stamps& stamps, std::unordered_set<std::string>& trusted)
    {
        if (depth > 16 || out.size() >= kMaxFiles || !running_.load()) return;
        int64_t ds; if (!dirStamp(dir, ds)) return;
        stamps[dir] = ds;
        const auto it = old.find(dir);
        if (it != old.end() && it->second == ds)
        {
            trusted.insert(dir);
            const auto k = kids.find(dir);
            if (k != kids.end()) for (const auto& c : k->second) { ++folders; walkQuick(c, depth + 1, out, folders, old, kids, stamps, trusted); }
            return;
        }
        for (const std::string& n : list_(dir))
        {
            if (n.empty() || n[0] == '.') continue;
            const std::string p = dir + "/" + n;
            if (isAudioName(n)) { out.push_back(p); continue; }
            uint64_t s; int64_t m; bool d = false;
            if (fileStat(p, s, m, d) && d) { ++folders; walkQuick(p, depth + 1, out, folders, old, kids, stamps, trusted); }
        }
        std::lock_guard<std::mutex> l(mx_); st_.listed = (int)out.size(); st_.folders = folders;
    }
    void scan(bool full, bool deep = false)
    {
        tk::bb::phase(tk::bb::thLibrary, "library pass (full*2+deep)", (int)full * 2 + (int)deep);
        std::vector<Source> src;
        Stamps old;
        bool quick;
        { std::lock_guard<std::mutex> l(mx_); src = sources_; quick = !full && !deep && snapOk_; if (quick) old = dirSnap_;
              st_.scanning = true; st_.done = 0; st_.todo = 0; st_.listed = 0; st_.folders = 0; st_.etaSec = -1.0; st_.busySec = 0.0;
              st_.current = quick ? "checking folders" : "listing"; st_.quick = quick;
              scanT0_ = std::chrono::steady_clock::now(); recountLocked(); }
        std::unordered_map<std::string, std::vector<std::string>> kids;
        for (const auto& kv : old) kids[parentDir(kv.first)].push_back(kv.first);
        Stamps stamps; std::unordered_set<std::string> trusted;
        if (!waitIdle()) return;
        // 1. list the files of the folders that are on and plugged in
        std::vector<std::string> files;
        std::vector<std::string> listedRoots;
        int folders = 0;
        for (const auto& s : src)
        {
            uint64_t sz; int64_t m; bool d = false;
            if (!s.on || !fileStat(s.path, sz, m, d) || !d) continue;
            const int f0 = folders;
            if (quick) walkQuick(s.path, 0, files, folders, old, kids, stamps, trusted);
            else walk(s.path, 0, files, folders, stamps);   // every subfolder, 16 levels deep
            listedRoots.push_back(s.path);
            std::lock_guard<std::mutex> l(mx_);
            for (auto& so : sources_) if (so.path == s.path) so.folders = folders - f0;
        }
        std::sort(files.begin(), files.end()); files.erase(std::unique(files.begin(), files.end()), files.end());
        // 2. what to analyse; what disappeared (in a listed folder, the file is gone)
        struct Todo { std::string path; uint64_t size; int64_t mtime; bool lenOnly; };   // lenOnly: an older index, only the length to read
        std::vector<Todo> todo;
        {
            std::vector<char> seen;
            {
                std::lock_guard<std::mutex> l(mx_); seen.assign(entries_.size(), 0);
            }
            for (const auto& p : files)
            {
                uint64_t sz = 0; int64_t mt = 0; bool d = false;
                if (!fileStat(p, sz, mt, d) || d) continue;
                std::lock_guard<std::mutex> l(mx_);
                auto it = byPath_.find(p);
                if (it != byPath_.end())
                {
                    seen[(size_t)it->second] = 1;
                    const Entry& e = entries_[(size_t)it->second];
                    if (!full && e.size == sz && e.mtime == mt)
                    {
                        if (e.f.ok && e.f.fileSec < 0.0f && !e.lenTried) todo.push_back({p, sz, mt, true});
                        continue;
                    }
                }
                todo.push_back({p, sz, mt, false});
            }
            std::lock_guard<std::mutex> l(mx_);
            if (!trusted.empty())   // 0.53: the files of the folders that did not change are there as they were
                for (size_t k = 0; k < entries_.size(); ++k)
                {
                    const Entry& e = entries_[k];
                    if (seen[k] || !trusted.count(parentDir(e.path))) continue;
                    seen[k] = 1;
                    if (e.f.ok && e.f.fileSec < 0.0f && !e.lenTried) todo.push_back({e.path, e.size, e.mtime, true});
                }
            std::vector<char> drop(entries_.size(), 0); int gone = 0;
            for (size_t k = 0; k < entries_.size(); ++k)
            {
                bool inListed = false; for (const auto& r : listedRoots) if (under(entries_[k].path, r)) { inListed = true; break; }
                if ((inListed && !seen[k]) || !coveredLocked(entries_[k].path)) { drop[k] = 1; ++gone; }
            }
            if (gone)
            {
                std::vector<Entry> keep; keep.reserve(entries_.size() - (size_t)gone);
                for (size_t k = 0; k < entries_.size(); ++k) if (!drop[k]) keep.push_back(std::move(entries_[k]));
                entries_.swap(keep); reindexLocked(); statsDirty_ = true; ++gen_; dirty_ = true;
            }
            st_.todo = (int)todo.size(); recountLocked();
        }
        // 3. analyse, a file at a time (the lengths an older index lacks first: only the header is read);
        // the index is written every 2 minutes (a big library's index weighs tens of MB) and at the end; an
        // interrupted pass resumes from there. Time left: the mean time per file, waits left out.
        std::stable_partition(todo.begin(), todo.end(), [](const Todo& t) { return t.lenOnly; });
        auto lastSave = std::chrono::steady_clock::now();
        double busySec = 0.0;
        int analysed = 0;
        for (size_t i = 0; i < todo.size() && running_.load(); ++i)
        {
            if (!waitIdle()) return;
            const auto t0 = std::chrono::steady_clock::now();
            { std::lock_guard<std::mutex> l(mx_); st_.current = baseOf(todo[i].path); st_.lengths = todo[i].lenOnly; }
            if (todo[i].lenOnly)
            {
                const float sec = (float)fileSecOf(todo[i].path);
                std::lock_guard<std::mutex> l(mx_);
                auto it = byPath_.find(todo[i].path);
                if (it != byPath_.end()) { entries_[(size_t)it->second].f.fileSec = sec; entries_[(size_t)it->second].lenTried = true; }
                statsDirty_ = true; dirty_ = true; st_.done = (int)i + 1;
                continue;
            }
            Entry e; e.path = todo[i].path; e.size = todo[i].size; e.mtime = todo[i].mtime;
            Audio a;
            if (!(read(e.path, a) && scanAn_.analyze(a, e.f))) e.f = Feat();   // kept (not analysed again) but never proposed
            else e.f.fileSec = (float)(a.totalSec > 0.0 ? a.totalSec : fileSecOf(e.path));
            e.lenTried = true; ++analysed;
            const int nc = clsOfPath(e.path);
            if (nc >= 0) { e.f.cls = (uint8_t)nc; e.f.src = csName; }
            else { e.f.cls = (uint8_t)Analyzer::ruleClass(e.f); e.f.src = csRule; }
            {
                std::lock_guard<std::mutex> l(mx_);
                auto it = byPath_.find(e.path);
                if (it != byPath_.end()) entries_[(size_t)it->second] = std::move(e);
                else { byPath_[e.path] = (int)entries_.size(); entries_.push_back(std::move(e)); }
                statsDirty_ = true; ++gen_; dirty_ = true; st_.done = (int)i + 1;
                busySec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() + 0.0003;
                if (analysed >= 20) st_.etaSec = busySec / (double)analysed * (double)(todo.size() - i - 1);
                st_.busySec = busySec;
                if ((i & 63) == 0) recountLocked();
            }
            if (std::chrono::steady_clock::now() - lastSave > std::chrono::minutes(2)) { saveIndex(); lastSave = std::chrono::steady_clock::now(); }
            std::this_thread::sleep_for(std::chrono::microseconds(300));
        }
        if (!running_.load()) return;
        {   // 0.53: a complete pass: the folders' dates, for the quick passes (those of the folders not listed now kept)
            std::lock_guard<std::mutex> l(mx_);
            for (const auto& kv : dirSnap_)
            {
                bool listed = false; for (const auto& r : listedRoots) if (kv.first == r || under(kv.first, r)) { listed = true; break; }
                if (!listed) stamps.insert(kv);
            }
            const bool changed = !snapOk_ || stamps != dirSnap_;
            dirSnap_.swap(stamps); snapOk_ = true;
            if (changed) snapDirty_ = true;
        }
        { std::lock_guard<std::mutex> l(mx_); st_.learning = analysed > 0; st_.etaSec = -1.0; }   // 0.53: shown only after new sounds
        learnAll();
        bool d;
        { std::lock_guard<std::mutex> l(mx_); d = dirty_; }
        tk::bb::phase(tk::bb::thLibrary, "library: saving the index", (int)d);
        if (d) saveIndex();
        saveFolders();
        tk::bb::phase(tk::bb::thLibrary, "library: idle");
        if (analysed > 0 && running_.load())
        {   // 0.45: how long this pass took (shown, and kept in sources.json)
            std::lock_guard<std::mutex> l(mx_);
            st_.lastFiles = analysed; st_.lastSec = busySec;
            st_.lastWall = std::chrono::duration<double>(std::chrono::steady_clock::now() - scanT0_).count();
            st_.lastWhen = (int64_t)std::time(nullptr);
        }
        if (analysed > 0) saveSources();
        std::lock_guard<std::mutex> l(mx_); st_.scanning = false; st_.learning = false; st_.lengths = false; st_.current.clear(); recountLocked(); ++gen_;
    }
    // sounds whose names say nothing take the class of their named neighbours: only those not voted on yet (all of
    // them when the named sounds changed a lot), 256 at a time so that searches go on meanwhile
    void learnAll()
    {
        size_t named = 0;
        {
            std::lock_guard<std::mutex> l(mx_);
            statsLocked();
            named = namedAll_;
            if (labelled_.size() < 24) return;
            if (named > learntWith_ + learntWith_ / 5 || named + named / 5 < learntWith_)   // 20 % more or fewer: all again
                for (auto& e : entries_) e.learnt = false;
            learntWith_ = named;
        }
        for (size_t from = 0; running_.load();)
        {
            std::lock_guard<std::mutex> l(mx_);
            if (from >= entries_.size()) break;
            statsLocked();
            int n = 0;
            for (; from < entries_.size() && n < 256; ++from)
            {
                Entry& e = entries_[from];
                if (!e.f.ok || e.f.src == csName || e.learnt) continue;
                ++n; e.learnt = true;
                const int c = learnLocked(e.f);
                if (c >= 0) { if (e.f.cls != c || e.f.src != csLearnt) { e.f.cls = (uint8_t)c; e.f.src = csLearnt; dirty_ = true; } }
                else if (e.f.src == csLearnt) { e.f.cls = (uint8_t)Analyzer::ruleClass(e.f); e.f.src = csRule; dirty_ = true; }
            }
            ++gen_;
        }
    }

    // ---- files
    std::string idxPath() const { return folder_ + "/index.bin"; }
    std::string dirPath() const { return folder_ + "/folders.bin"; }
    // 0.53: folders.bin: "MTDIR1", count, then per folder: length (2), path, date (8)
    void saveFolders()
    {
        Stamps copy;
        { std::lock_guard<std::mutex> l(mx_); if (!snapDirty_) return; copy = dirSnap_; snapDirty_ = false; }
        ensureFolder();
        const std::string tmp = dirPath() + ".tmp";
        FILE* f = std::fopen(tmp.c_str(), "wb"); if (!f) return;
        const uint32_t n = (uint32_t)copy.size();
        bool ok = std::fwrite("MTDIR1\0\0", 1, 8, f) == 8 && std::fwrite(&n, 4, 1, f) == 1;
        for (const auto& kv : copy)
        {
            const uint16_t len = (uint16_t)std::min<size_t>(kv.first.size(), 65535);
            ok = ok && std::fwrite(&len, 2, 1, f) == 1 && std::fwrite(kv.first.data(), 1, len, f) == len && std::fwrite(&kv.second, 8, 1, f) == 1;
        }
        ok = (std::fclose(f) == 0) && ok;
        if (ok) std::rename(tmp.c_str(), dirPath().c_str()); else std::remove(tmp.c_str());
    }
    bool loadFolders()
    {
        FILE* f = std::fopen(dirPath().c_str(), "rb"); if (!f) return false;
        std::vector<uint8_t> d; uint8_t b[65536]; size_t r;
        while ((r = std::fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + r);
        std::fclose(f);
        if (d.size() < 12 || std::memcmp(d.data(), "MTDIR1", 6) != 0) return false;
        uint32_t n; std::memcpy(&n, &d[8], 4);
        Stamps m; size_t p = 12;
        for (uint32_t i = 0; i < n; ++i)
        {
            if (p + 2 > d.size()) return false;
            uint16_t len; std::memcpy(&len, &d[p], 2); p += 2;
            if (p + len + 8 > d.size()) return false;
            std::string path((const char*)&d[p], len); p += len;
            int64_t st; std::memcpy(&st, &d[p], 8); p += 8;
            m[path] = st;
        }
        std::lock_guard<std::mutex> l(mx_); dirSnap_.swap(m);
        return true;
    }
    std::string srcPath() const { return folder_ + "/sources.json"; }
    void ensureFolder() const
    {
#if defined(_WIN32) && !defined(__MINGW32__)
        _mkdir(folder_.c_str());
#elif defined(_WIN32)
        mkdir(folder_.c_str());
#else
        mkdir(folder_.c_str(), 0755);
#endif
    }
    static std::string jsonQ(const std::string& s)
    {
        std::string o = "\"";
        for (char ch : s) { if (ch == '"' || ch == '\\') o += '\\'; if ((unsigned char)ch < 0x20) { o += ' '; continue; } o += ch; }
        return o + "\"";
    }
    void saveSources()
    {
        std::string t = "{\n  \"version\": 1,\n";
        {
            std::lock_guard<std::mutex> l(mx_);
            if (st_.lastFiles > 0)
            {
                char b[200];
                std::snprintf(b, sizeof b, "  \"lastScan\": {\"files\": %d, \"seconds\": %.1f, \"wall\": %.1f, \"when\": %lld},\n",
                              st_.lastFiles, st_.lastSec, st_.lastWall, (long long)st_.lastWhen);
                t += b;
            }
            t += "  \"sources\": [";
            for (size_t k = 0; k < sources_.size(); ++k)
                t += std::string(k ? "," : "") + "\n    {\"path\": " + jsonQ(sources_[k].path) + ", \"on\": " + (sources_[k].on ? "true" : "false") + "}";
        }
        t += "\n  ]\n}\n";
        ensureFolder();
        const std::string tmp = srcPath() + ".tmp";
        if (FILE* f = std::fopen(tmp.c_str(), "wb")) { std::fwrite(t.data(), 1, t.size(), f); std::fclose(f); std::rename(tmp.c_str(), srcPath().c_str()); }
    }
    void loadSources()
    {
        FILE* f = std::fopen(srcPath().c_str(), "rb"); if (!f) return;
        std::string t; char b[4096]; size_t r; while ((r = std::fread(b, 1, sizeof b, f)) > 0) t.append(b, r); std::fclose(f);
        // small reader for our own file: {"path": "...", "on": true|false}, "lastScan": {...}
        std::lock_guard<std::mutex> l(mx_);
        auto num = [&](const char* key, size_t from, size_t to) -> double {
            const size_t k = t.find(std::string("\"") + key + "\"", from);
            if (k == std::string::npos || k > to) return 0.0;
            return std::atof(t.c_str() + t.find(':', k) + 1); };
        const size_t ls = t.find("\"lastScan\"");
        if (ls != std::string::npos)
        {
            const size_t le = t.find('}', ls);
            st_.lastFiles = (int)num("files", ls, le); st_.lastSec = num("seconds", ls, le); st_.lastWall = num("wall", ls, le);
            st_.lastWhen = (int64_t)num("when", ls, le);
        }
        size_t p = 0;
        while ((p = t.find("\"path\"", p)) != std::string::npos)
        {
            size_t q = t.find('"', t.find(':', p) + 1); if (q == std::string::npos) break;
            std::string s; size_t i = q + 1;
            for (; i < t.size() && t[i] != '"'; ++i) { if (t[i] == '\\' && i + 1 < t.size()) ++i; s += t[i]; }
            const size_t on = t.find("\"on\"", i), close = t.find('}', i);
            bool isOn = true;
            if (on != std::string::npos && on < close) isOn = t.compare(t.find(':', on) + 1, 6, " false") != 0 && t.compare(t.find(':', on) + 1, 5, "false") != 0;
            if (!s.empty()) sources_.push_back({s, isOn, 0, true});
            p = i;
        }
    }
    void saveIndex()
    {
        std::vector<uint8_t> d;
        auto put = [&](const void* p, size_t n) { const uint8_t* b = (const uint8_t*)p; d.insert(d.end(), b, b + n); };
        {
            std::lock_guard<std::mutex> l(mx_);
            dirty_ = false;
            // 0.45: version 2: + the version of the rules from names, the file's duration
            const char magic[8] = {'M', 'T', 'S', 'I', 'M', '2', 0, 0};
            put(magic, 8);
            const uint32_t ver = kFeatVer, dim = kDim, n = (uint32_t)entries_.size(), cv = kClsVer;
            put(&ver, 4); put(&dim, 4); put(&n, 4); put(&cv, 4);
            for (const auto& e : entries_)
            {
                const uint16_t len = (uint16_t)std::min<size_t>(e.path.size(), 65535);
                put(&len, 2); put(e.path.data(), len); put(&e.size, 8); put(&e.mtime, 8);
                const uint8_t m[4] = {e.f.cls, e.f.src, e.f.ok, (uint8_t)((e.learnt ? 1 : 0) | (e.lenTried ? 2 : 0))}; put(m, 4);
                put(&e.f.dur, 4); put(&e.f.fileSec, 4); put(e.f.v, sizeof(float) * kDim);
            }
        }
        ensureFolder();
        const std::string tmp = idxPath() + ".tmp";
        FILE* f = std::fopen(tmp.c_str(), "wb"); if (!f) return;
        const bool ok = std::fwrite(d.data(), 1, d.size(), f) == d.size();
        std::fclose(f);
        if (ok) std::rename(tmp.c_str(), idxPath().c_str());
    }
    void loadIndex()
    {
        FILE* f = std::fopen(idxPath().c_str(), "rb"); if (!f) return;
        std::vector<uint8_t> d; uint8_t b[65536]; size_t r;
        while ((r = std::fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + r);
        std::fclose(f);
        if (d.size() < 20 || (std::memcmp(d.data(), "MTSIM1", 6) != 0 && std::memcmp(d.data(), "MTSIM2", 6) != 0)) return;
        const bool v2 = d[5] == '2';
        uint32_t ver, dim, n, cv = 1; std::memcpy(&ver, &d[8], 4); std::memcpy(&dim, &d[12], 4); std::memcpy(&n, &d[16], 4);
        size_t p = 20;
        if (v2) { if (d.size() < 24) return; std::memcpy(&cv, &d[20], 4); p = 24; }
        if (dim != (uint32_t)kDim) return;
        std::lock_guard<std::mutex> l(mx_);
        for (uint32_t i = 0; i < n; ++i)
        {
            if (p + 2 > d.size()) break;
            uint16_t len; std::memcpy(&len, &d[p], 2); p += 2;
            const size_t need = (size_t)len + 8 + 8 + 4 + 4 + (v2 ? 4 : 0) + sizeof(float) * kDim;
            if (p + need > d.size()) break;
            Entry e; e.path.assign((const char*)&d[p], len); p += len;
            std::memcpy(&e.size, &d[p], 8); p += 8; std::memcpy(&e.mtime, &d[p], 8); p += 8;
            e.f.cls = d[p]; e.f.src = d[p + 1]; e.f.ok = d[p + 2]; e.learnt = (d[p + 3] & 1) != 0; e.lenTried = (d[p + 3] & 2) != 0; p += 4;
            std::memcpy(&e.f.dur, &d[p], 4); p += 4;
            if (v2) { std::memcpy(&e.f.fileSec, &d[p], 4); p += 4; }   // version 1: the next pass reads the lengths
            std::memcpy(e.f.v, &d[p], sizeof(float) * kDim); p += sizeof(float) * kDim;
            if (ver != kFeatVer) e.mtime = -1;   // older analysis: analysed again by the next pass (kept meanwhile)
            if (e.f.cls >= kNumCls) e.f.cls = cOther;
            if (cv != kClsVer && e.f.ok)   // new rules from names (0.45: vocal, rim, shaker, crash ...; 0.46: chord, pad, lead, keys, drum / music loop): sorted again, no analysis
            {
                const int c = clsOfPath(e.path);
                if (c >= 0) { e.f.cls = (uint8_t)c; e.f.src = csName; }
                else { e.f.cls = (uint8_t)Analyzer::ruleClass(e.f); e.f.src = csRule; }
                e.learnt = false; dirty_ = true;
            }
            entries_.push_back(std::move(e));
        }
        reindexLocked(); statsDirty_ = true; recountLocked();
        if (cv == kClsVer) for (const auto& e : entries_) if (e.f.ok && e.f.src == csName) ++learntWith_;   // the votes saved were made with these
        ++gen_;
    }
};

}} // namespace tk::sim
