// tk_kit.h - MPCtakt's kit files (0.18): a small JSON reader / writer and the kit layout on disk.
//
// A kit is one text file, the same on the desktop and on the MPC (copy the Kits folder to move kits around):
//
//   Kits/Bank 000/001 My Kit.json      bank 0, program 1 (Program Change 0), name "My Kit"
//
//   { "format": "MPCtakt kit", "version": 1, "name": "My Kit",
//     "instruments": [ { "sample": "01 Kick.wav", "level": 0.8, "pitch": 0, ... }, ... 16 entries ] }
//
// Samples are stored by file name (relative to the samples folder), never by number, so adding or removing files does
// not change a kit. Unknown keys are ignored and missing keys keep the instrument's default, so old kits stay loadable.
// Worker thread only (file I/O and allocation); never called from the audio thread.
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>
#if !defined(_WIN32) || defined(__MINGW32__)   // 0.42.1: MinGW (desktop Windows builds) has both
#include <dirent.h>
#include <sys/stat.h>
#endif
#if defined(_WIN32)
#include <direct.h>
#endif

namespace tk {

// ---- a minimal JSON value (enough for kit files) ----------------------------------------------
struct Json
{
    enum class T { Null, Bool, Num, Str, Arr, Obj } t = T::Null;
    bool b = false; double n = 0.0; std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;   // key order kept

    const Json* get(const char* key) const { for (auto& kv : o) if (kv.first == key) return &kv.second; return nullptr; }
    double num(const char* key, double def) const { const Json* j = get(key); return j && j->t == T::Num ? j->n : (j && j->t == T::Bool ? (j->b ? 1.0 : 0.0) : def); }
    std::string str(const char* key, const std::string& def = "") const { const Json* j = get(key); return j && j->t == T::Str ? j->s : def; }
};

class JsonReader
{
public:
    explicit JsonReader(const std::string& text) : p_(text.c_str()), e_(text.c_str() + text.size()) {}
    bool parse(Json& out) { ws(); if (!value(out, 0)) return false; ws(); return p_ == e_; }
private:
    const char* p_; const char* e_;
    void ws() { while (p_ < e_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r')) ++p_; }
    bool lit(const char* w) { size_t n = std::strlen(w); if ((size_t)(e_ - p_) < n || std::strncmp(p_, w, n) != 0) return false; p_ += n; return true; }
    bool string(std::string& s)
    {
        if (p_ >= e_ || *p_ != '"') return false;
        ++p_;
        while (p_ < e_ && *p_ != '"')
        {
            char c = *p_++;
            if (c != '\\') { s += c; continue; }
            if (p_ >= e_) return false;
            c = *p_++;
            switch (c)
            {
                case 'n': s += '\n'; break; case 't': s += '\t'; break; case 'r': s += '\r'; break;
                case 'b': s += '\b'; break; case 'f': s += '\f'; break;
                case 'u':
                {
                    if (e_ - p_ < 4) return false;
                    unsigned v = (unsigned)std::strtoul(std::string(p_, 4).c_str(), nullptr, 16); p_ += 4;
                    if (v < 0x80) s += (char)v;                                   // UTF-8 encode (no surrogate pairs)
                    else if (v < 0x800) { s += (char)(0xC0 | (v >> 6)); s += (char)(0x80 | (v & 0x3F)); }
                    else { s += (char)(0xE0 | (v >> 12)); s += (char)(0x80 | ((v >> 6) & 0x3F)); s += (char)(0x80 | (v & 0x3F)); }
                    break;
                }
                default: s += c; break;                                         // \" \\ \/
            }
        }
        if (p_ >= e_) return false;
        ++p_; return true;
    }
    bool value(Json& v, int depth)
    {
        if (depth > 96 || p_ >= e_) return false;
        const char c = *p_;
        if (c == '{')
        {
            ++p_; v.t = Json::T::Obj; ws();
            if (p_ < e_ && *p_ == '}') { ++p_; return true; }
            for (;;)
            {
                ws(); std::string k; if (!string(k)) return false;
                ws(); if (p_ >= e_ || *p_ != ':') return false; ++p_; ws();
                Json x; if (!value(x, depth + 1)) return false;
                v.o.emplace_back(std::move(k), std::move(x));
                ws(); if (p_ < e_ && *p_ == ',') { ++p_; continue; }
                if (p_ < e_ && *p_ == '}') { ++p_; return true; }
                return false;
            }
        }
        if (c == '[')
        {
            ++p_; v.t = Json::T::Arr; ws();
            if (p_ < e_ && *p_ == ']') { ++p_; return true; }
            for (;;)
            {
                ws(); Json x; if (!value(x, depth + 1)) return false;
                v.a.push_back(std::move(x));
                ws(); if (p_ < e_ && *p_ == ',') { ++p_; continue; }
                if (p_ < e_ && *p_ == ']') { ++p_; return true; }
                return false;
            }
        }
        if (c == '"') { v.t = Json::T::Str; return string(v.s); }
        if (lit("true")) { v.t = Json::T::Bool; v.b = true; return true; }
        if (lit("false")) { v.t = Json::T::Bool; v.b = false; return true; }
        if (lit("null")) { v.t = Json::T::Null; return true; }
        char* end = nullptr;
        const std::string rest(p_, (size_t)std::min<long>(e_ - p_, 64));
        const double d = std::strtod(rest.c_str(), &end);
        if (end == rest.c_str()) return false;
        p_ += end - rest.c_str(); v.t = Json::T::Num; v.n = d; return true;
    }
};

inline std::string jsonQuote(const std::string& s)
{
    std::string o = "\"";
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
inline std::string jsonNum(double v)
{
    char b[32]; std::snprintf(b, sizeof b, "%.6g", v); return b;
}

// ---- files ------------------------------------------------------------------------------------
inline bool readFile(const std::string& path, std::string& out)
{
    FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false;
    out.clear(); char buf[4096]; size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) { out.append(buf, n); if (out.size() > (4u << 20)) break; }
    std::fclose(f); return true;
}
// write via a temporary file, then rename: a crash never leaves half a kit
inline bool writeFile(const std::string& path, const std::string& text)
{
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb"); if (!f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    if (std::fclose(f) != 0 || !ok) { std::remove(tmp.c_str()); return false; }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}
inline bool makeDir(const std::string& path)
{
#if !defined(_WIN32)
    struct stat st; if (stat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
    return mkdir(path.c_str(), 0755) == 0;
#elif defined(__MINGW32__)
    struct stat st; if (stat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
    return _mkdir(path.c_str()) == 0;
#else
    (void)path; return false;
#endif
}
inline std::vector<std::string> listDir(const std::string& path)
{
    std::vector<std::string> v;
#if !defined(_WIN32) || defined(__MINGW32__)
    if (DIR* d = opendir(path.c_str())) { while (dirent* e = readdir(d)) if (e->d_name[0] != '.') v.push_back(e->d_name); closedir(d); }
#else
    (void)path;
#endif
    return v;
}
inline std::string lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }

// "Bank 007" folder of a bank
inline std::string bankFolder(int bank) { char b[16]; std::snprintf(b, sizeof b, "Bank %03d", bank); return b; }

// 0.32: the folder of a bank inside the kits folder: "Bank 007", or "Bank 007 <name>" once renamed ("" if none yet)
inline std::string findBankFolder(const std::string& kitsDir, int bank, std::string* name = nullptr)
{
    const std::string base = bankFolder(bank);
    std::vector<std::string> v = listDir(kitsDir);
    std::sort(v.begin(), v.end());
    for (const std::string& f : v)
        if (f == base || (f.size() > base.size() + 1 && f.compare(0, base.size(), base) == 0 && f[base.size()] == ' '))
        {
            if (name) *name = f.size() > base.size() + 1 ? f.substr(base.size() + 1) : std::string();
            return f;
        }
    return "";
}

// The file of program `prog` (1..128) in a bank folder: the first "NNN*.json" whose number is prog (or "" if none).
// Its name (between the number and ".json") is the kit name.
inline std::string findKitFile(const std::string& bankDir, int prog, std::string* name = nullptr)
{
    std::vector<std::string> files = listDir(bankDir);
    std::sort(files.begin(), files.end());
    for (const std::string& f : files)
    {
        if (f.size() < 8 || lower(f.substr(f.size() - 5)) != ".json") continue;
        size_t i = 0; while (i < f.size() && std::isdigit((unsigned char)f[i])) ++i;
        if (i == 0 || std::atoi(f.substr(0, i).c_str()) != prog) continue;
        if (name)
        {
            size_t j = i; while (j < f.size() && (f[j] == ' ' || f[j] == '_' || f[j] == '-')) ++j;
            *name = f.substr(j, f.size() - 5 - j);
        }
        return f;
    }
    return "";
}

// a file name that is safe on the MPC and on every desktop: letters, digits, space . _ -
inline std::string safeName(const std::string& n)
{
    std::string o;
    for (unsigned char c : n) o += (std::isalnum(c) || c == ' ' || c == '.' || c == '_' || c == '-' || c >= 0x80) ? (char)c : '_';
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o.empty() ? std::string("Kit") : o.substr(0, 40);
}

} // namespace tk
