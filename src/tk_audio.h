// tk_audio.h - reading audio files for MPCtakt (0.24): WAV, AIFF / AIFC, FLAC, MP3, Ogg Vorbis.
//
//   WAV        the SDK's reader (dsp::loadWav), then dr_wav for what it does not read (ADPCM, A-law, mu-law, ...)
//   AIFF/AIFC  read here (8 / 16 / 24 / 32-bit PCM, big or little endian 'sowt', 32 / 64-bit float)
//   FLAC       dr_flac (David Reid, public domain or MIT-0)
//   MP3        dr_mp3 (David Reid, public domain or MIT-0)
//   Ogg Vorbis stb_vorbis (Sean Barrett, public domain or MIT)
// The decoders are compiled once, in tk_decoders.cpp. Worker thread only (file I/O, allocation).
// maxSec limits what is read, so a long MP3 never fills the memory: only its first maxSec seconds are decoded.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "dsp/wav.h"

namespace tk {

// decoders (tk_decoders.cpp)
bool decodeFlac(const std::string& path, dsp::WavData& out, double maxSec);
bool decodeMp3(const std::string& path, dsp::WavData& out, double maxSec);
bool decodeOgg(const std::string& path, dsp::WavData& out, double maxSec);
bool decodeWavDr(const std::string& path, dsp::WavData& out, double maxSec);
bool gunzipFile(const std::string& path, std::string& out);   // 0.27: MPC 3 program files

inline std::string extOf(const std::string& name)
{
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot + 1 >= name.size()) return "";
    std::string e = name.substr(dot + 1);
    for (char& c : e) c = (char)((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
    return e;
}
inline bool isAudioFile(const std::string& name)
{
    const std::string e = extOf(name);
    return e == "wav" || e == "aif" || e == "aiff" || e == "aifc" || e == "flac" || e == "mp3" || e == "ogg";
}
// "01 Kick.flac" -> "01 Kick"
inline std::string stripExt(const std::string& name)
{
    const size_t dot = name.find_last_of('.');
    return (dot == std::string::npos || dot == 0) ? name : name.substr(0, dot);
}

// ---- AIFF / AIFC ----------------------------------------------------------------------------------------------------
inline double aiffRate(const uint8_t* p)   // 80-bit IEEE 754 extended, big endian
{
    const int expo = ((p[0] & 0x7F) << 8) | p[1];
    uint64_t mant = 0; for (int i = 0; i < 8; ++i) mant = (mant << 8) | p[2 + i];
    if (expo == 0 && mant == 0) return 0.0;
    double v = (double)mant * std::ldexp(1.0, expo - 16383 - 63);
    return (p[0] & 0x80) ? -v : v;
}
inline bool parseAiff(const std::vector<uint8_t>& d, dsp::WavData& out, double maxSec)
{
    auto be32 = [&](size_t p) { return ((uint32_t)d[p] << 24) | ((uint32_t)d[p + 1] << 16) | ((uint32_t)d[p + 2] << 8) | d[p + 3]; };
    auto be16 = [&](size_t p) { return (uint32_t)((d[p] << 8) | d[p + 1]); };
    if (d.size() < 12 || std::memcmp(&d[0], "FORM", 4) != 0) return false;
    const bool aifc = std::memcmp(&d[8], "AIFC", 4) == 0;
    if (!aifc && std::memcmp(&d[8], "AIFF", 4) != 0) return false;
    int ch = 0, bits = 0; uint32_t frames = 0; double rate = 0; char comp[5] = "NONE";
    size_t ssnd = 0, ssndLen = 0;
    for (size_t p = 12; p + 8 <= d.size();)
    {
        const uint32_t len = be32(p + 4);
        const size_t body = p + 8;
        if (body + len > d.size() && std::memcmp(&d[p], "SSND", 4) != 0) break;
        if (std::memcmp(&d[p], "COMM", 4) == 0 && len >= 18)
        {
            ch = (int)be16(body); frames = be32(body + 2); bits = (int)be16(body + 6); rate = aiffRate(&d[body + 8]);
            if (aifc && len >= 22) std::memcpy(comp, &d[body + 18], 4);
        }
        else if (std::memcmp(&d[p], "SSND", 4) == 0 && len >= 8)
        {
            const uint32_t offset = be32(body);
            ssnd = body + 8 + offset; ssndLen = std::min<size_t>(len - 8 - offset, d.size() > ssnd ? d.size() - ssnd : 0);
        }
        p = body + len + (len & 1);
    }
    if (ch < 1 || rate <= 0.0 || !ssnd) return false;
    const std::string c(comp, 4);
    const bool little = c == "sowt";
    const bool fl32 = c == "fl32" || c == "FL32", fl64 = c == "fl64" || c == "FL64";
    if (!(c == "NONE" || c == "none" || little || fl32 || fl64)) return false;   // compressed AIFC: not read
    const int bytes = fl64 ? 8 : fl32 ? 4 : (bits + 7) / 8;
    if (bytes < 1 || bytes > 8) return false;
    size_t n = std::min<size_t>(frames, ssndLen / ((size_t)bytes * (size_t)ch));
    if (maxSec > 0.0) n = std::min<size_t>(n, (size_t)(maxSec * rate));
    out.sampleRate = rate; out.channels.assign((size_t)ch, std::vector<float>(n));
    for (size_t i = 0; i < n; ++i)
        for (int k = 0; k < ch; ++k)
        {
            const uint8_t* s = &d[ssnd + (i * (size_t)ch + (size_t)k) * (size_t)bytes];
            float v = 0.0f;
            if (fl32) { uint32_t u = ((uint32_t)s[0] << 24) | ((uint32_t)s[1] << 16) | ((uint32_t)s[2] << 8) | s[3]; float f; std::memcpy(&f, &u, 4); v = f; }
            else if (fl64) { uint64_t u = 0; for (int b = 0; b < 8; ++b) u = (u << 8) | s[b]; double f; std::memcpy(&f, &u, 8); v = (float)f; }
            else
            {
                int64_t x = 0;
                for (int b = 0; b < bytes; ++b) x = (x << 8) | (little ? s[bytes - 1 - b] : s[b]);
                const int shift = 64 - 8 * bytes; x = (int64_t)((uint64_t)x << shift) >> shift;   // sign-extend
                v = (float)((double)x / (double)(1ULL << (8 * bytes - 1)));
            }
            out.channels[(size_t)k][i] = v;
        }
    return n > 0;
}

// ---- any supported file -----------------------------------------------------------------------------------------------
inline bool loadAudio(const std::string& path, dsp::WavData& out, double maxSec)
{
    const std::string e = extOf(path);
    out = dsp::WavData();
    if (e == "flac") return decodeFlac(path, out, maxSec);
    if (e == "mp3") return decodeMp3(path, out, maxSec);
    if (e == "ogg") return decodeOgg(path, out, maxSec);
    if (e == "aif" || e == "aiff" || e == "aifc")
    {
        FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false;
        std::vector<uint8_t> d; uint8_t buf[65536]; size_t r;
        while ((r = std::fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + r);
        std::fclose(f);
        return parseAiff(d, out, maxSec);
    }
    if (dsp::loadWav(path, out) && out.numFrames() > 0) return true;
    out = dsp::WavData();
    return decodeWavDr(path, out, maxSec);   // WAV variants the SDK's reader does not know
}

} // namespace tk
