// tk_decoders.cpp - the third-party decoders of tk_audio.h, compiled once (0.24).
//   dr_flac, dr_mp3, dr_wav: David Reid, public domain or MIT-0 (licences at the end of each file, src/third_party/)
//   stb_vorbis: Sean Barrett, public domain or MIT (licence at the end of src/third_party/stb_vorbis.c)
// Their own warnings are silenced here only.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#if defined(__clang__)
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#pragma GCC diagnostic ignored "-Wshadow"
#endif
#if defined(_WIN32)
// 0.42.1: windows.h first. stb_vorbis redefines __forceinline and L/C/R; included after it, the Windows
// headers emit MapViewOfFile2 out of line (link error) and break on bit-field names.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_OGG
#include "third_party/dr_flac.h"
#define DR_MP3_IMPLEMENTATION
#include "third_party/dr_mp3.h"
#define DR_WAV_IMPLEMENTATION
#include "third_party/dr_wav.h"
#define STB_VORBIS_NO_PUSHDATA_API
#include "third_party/stb_vorbis.c"
#undef L   // 0.42.1: stb_vorbis leaves L, C, R defined; windows.h (desktop Windows builds) uses them as field names
#undef C
#undef R
// stb_image only for its zlib inflater (MPC program files, .xpm, are gzip): no image format is compiled in
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "third_party/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include "tk_audio.h"

namespace tk {

namespace {
// interleaved float -> channels, at most maxFrames
void deinterleave(const float* x, size_t frames, int ch, dsp::WavData& out)
{
    out.channels.assign((size_t)ch, std::vector<float>(frames));
    for (size_t i = 0; i < frames; ++i)
        for (int k = 0; k < ch; ++k) out.channels[(size_t)k][i] = x[i * (size_t)ch + (size_t)k];
}
size_t limitFrames(double rate, double maxSec, size_t total)
{
    if (maxSec <= 0.0) return total;
    return std::min(total, (size_t)(maxSec * rate));
}
} // namespace

bool decodeFlac(const std::string& path, dsp::WavData& out, double maxSec)
{
    drflac* f = drflac_open_file(path.c_str(), nullptr);
    if (!f) return false;
    const int ch = (int)f->channels;
    const size_t want = limitFrames((double)f->sampleRate, maxSec, f->totalPCMFrameCount ? (size_t)f->totalPCMFrameCount : (size_t)(600.0 * f->sampleRate));
    std::vector<float> buf(want * (size_t)ch);
    const size_t got = (size_t)drflac_read_pcm_frames_f32(f, want, buf.data());
    out.sampleRate = (double)f->sampleRate;
    drflac_close(f);
    if (got == 0 || ch < 1) return false;
    deinterleave(buf.data(), got, ch, out);
    return true;
}

bool decodeMp3(const std::string& path, dsp::WavData& out, double maxSec)
{
    drmp3 m;
    if (!drmp3_init_file(&m, path.c_str(), nullptr)) return false;
    const int ch = (int)m.channels;
    const double rate = (double)m.sampleRate;
    const size_t cap = limitFrames(rate, maxSec, (size_t)(600.0 * rate));   // read in chunks, up to the limit
    std::vector<float> all; std::vector<float> chunk(4096 * (size_t)ch);
    size_t total = 0;
    while (total < cap)
    {
        const size_t n = (size_t)drmp3_read_pcm_frames_f32(&m, std::min<size_t>(4096, cap - total), chunk.data());
        if (n == 0) break;
        all.insert(all.end(), chunk.begin(), chunk.begin() + (long)(n * (size_t)ch));
        total += n;
    }
    drmp3_uninit(&m);
    if (total == 0 || ch < 1) return false;
    out.sampleRate = rate;
    deinterleave(all.data(), total, ch, out);
    return true;
}

bool decodeOgg(const std::string& path, dsp::WavData& out, double maxSec)
{
    int err = 0;
    stb_vorbis* v = stb_vorbis_open_filename(path.c_str(), &err, nullptr);
    if (!v) return false;
    const stb_vorbis_info info = stb_vorbis_get_info(v);
    const int ch = info.channels;
    const double rate = (double)info.sample_rate;
    const size_t cap = limitFrames(rate, maxSec, (size_t)(600.0 * rate));
    std::vector<float> all; std::vector<float> chunk(4096 * (size_t)std::max(1, ch));
    size_t total = 0;
    while (total < cap && ch > 0)
    {
        const int n = stb_vorbis_get_samples_float_interleaved(v, ch, chunk.data(), (int)(std::min<size_t>(4096, cap - total) * (size_t)ch));
        if (n <= 0) break;
        all.insert(all.end(), chunk.begin(), chunk.begin() + (long)((size_t)n * (size_t)ch));
        total += (size_t)n;
    }
    stb_vorbis_close(v);
    if (total == 0 || ch < 1) return false;
    out.sampleRate = rate;
    deinterleave(all.data(), total, ch, out);
    return true;
}

bool gunzipFile(const std::string& path, std::string& out)
{
    FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false;
    std::vector<unsigned char> d; unsigned char buf[65536]; size_t r;
    while ((r = std::fread(buf, 1, sizeof buf, f)) > 0) { d.insert(d.end(), buf, buf + r); if (d.size() > (64u << 20)) break; }
    std::fclose(f);
    if (d.size() < 18 || d[0] != 0x1f || d[1] != 0x8b || d[2] != 8) return false;
    const int flg = d[3]; size_t p = 10;
    if (flg & 4) { if (p + 2 > d.size()) return false; p += 2 + (size_t)(d[p] | (d[p + 1] << 8)); }
    if (flg & 8) { while (p < d.size() && d[p]) ++p; ++p; }
    if (flg & 16) { while (p < d.size() && d[p]) ++p; ++p; }
    if (flg & 2) p += 2;
    if (p >= d.size()) return false;
    int len = 0;
    char* x = stbi_zlib_decode_noheader_malloc((const char*)d.data() + p, (int)(d.size() - p), &len);
    if (!x) return false;
    out.assign(x, (size_t)len); STBI_FREE(x);
    return true;
}

bool decodeWavDr(const std::string& path, dsp::WavData& out, double maxSec)
{
    drwav w;
    if (!drwav_init_file(&w, path.c_str(), nullptr)) return false;
    const int ch = (int)w.channels;
    const size_t want = limitFrames((double)w.sampleRate, maxSec, (size_t)w.totalPCMFrameCount);
    std::vector<float> buf(want * (size_t)std::max(1, ch));
    const size_t got = (size_t)drwav_read_pcm_frames_f32(&w, want, buf.data());
    out.sampleRate = (double)w.sampleRate;
    drwav_uninit(&w);
    if (got == 0 || ch < 1) return false;
    deinterleave(buf.data(), got, ch, out);
    return true;
}

} // namespace tk
