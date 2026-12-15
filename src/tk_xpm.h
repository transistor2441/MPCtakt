// tk_xpm.h - reading an MPC drum program (.xpm) to build an MPCtakt kit (0.27).
//
// MPC 3 writes a .xpm as gzip of: "ACVS\n<version>\nSerialisableProgramData\njson\n<OS>\n{json}". In the json,
// data.drum.instruments[0..127] are the pads A01..H16; each has layersv[] (sampleFile, coarseTune, fineTune, pitch,
// volume.gainCoefficient, pan 0..1, sampleStart, sampleEnd (0 = end of the file), direction), coarseTune, fineTune,
// monophonic, whichMuteGroup and synthSection.ampEnvelope.OneShot. MPC 2 wrote plain XML (<Instrument number="1">
// <Layer> <SampleName>...); only the sample, the tune, the pan and the volume are read from it.
// The samples sit next to the .xpm, or in "<program>_[ProgramData]" (saved with the program), or in the project's
// "_[ProjectData]" folder; the caller looks for them.
// Worker thread only.
#pragma once

#include <cmath>
#include <string>
#include <vector>

#include "tk_audio.h"
#include "tk_kit.h"

namespace tk {

struct XpmPad
{
    std::string file;                 // file name as written in the program ("" = no sample)
    double semis = 0.0, gainDb = 0.0, pan = 0.0;   // pan -1..+1
    long   start = 0, end = 0;        // frames of the original file, end 0 = to the end
    bool   reverse = false, oneShot = true, mono = false;
    int    choke = 0;                 // MPC mute group (0 = none)
};

inline const Json* jget(const Json* o, const char* k) { return o && o->t == Json::T::Obj ? o->get(k) : nullptr; }
inline double jnum(const Json* o, double def = 0.0)
{
    if (!o) return def;
    if (o->t == Json::T::Num) return o->n;
    if (o->t == Json::T::Bool) return o->b ? 1.0 : 0.0;
    if (o->t == Json::T::Obj) { if (const Json* v = o->get("value0")) return jnum(v, def); }
    return def;
}

// MPC 3 (gzip + json)
inline bool parseXpmJson(const std::string& text, std::vector<XpmPad>& pads, std::string& name, int bank)
{
    const size_t brace = text.find('{');
    if (brace == std::string::npos) return false;
    Json root;
    if (!JsonReader(text.substr(brace)).parse(root)) return false;
    const Json* data = jget(&root, "data");
    name = data && jget(data, "name") && jget(data, "name")->t == Json::T::Str ? jget(data, "name")->s : std::string();
    const Json* ins = jget(jget(data, "drum"), "instruments");
    if (!ins || ins->t != Json::T::Arr) return false;
    pads.assign(16, XpmPad());
    for (int k = 0; k < 16; ++k)
    {
        const size_t i = (size_t)(bank * 16 + k);
        if (i >= ins->a.size()) break;
        const Json& in = ins->a[i];
        XpmPad& p = pads[(size_t)k];
        const Json* layers = jget(&in, "layersv");
        const Json* L = nullptr;
        if (layers && layers->t == Json::T::Arr)
            for (const Json& l : layers->a)
            {
                const Json* f = jget(&l, "sampleFile");
                if (f && f->t == Json::T::Str && !f->s.empty() && jnum(jget(&l, "active"), 1.0) > 0.5) { L = &l; break; }
            }
        if (!L) continue;
        p.file = jget(L, "sampleFile")->s;
        p.semis = jnum(jget(&in, "coarseTune")) + jnum(jget(L, "coarseTune")) + jnum(jget(L, "pitch"))
                + (jnum(jget(&in, "fineTune")) + jnum(jget(L, "fineTune"))) / 100.0;
        const double g = jnum(jget(jget(L, "volume"), "gainCoefficient"), 1.0);
        p.gainDb = g > 1e-6 ? 20.0 * std::log10(g) : -24.0;
        p.pan = (jnum(jget(L, "pan"), 0.5) - 0.5) * 2.0;
        p.start = (long)jnum(jget(L, "sampleStart")); p.end = (long)jnum(jget(L, "sampleEnd"));
        p.reverse = jnum(jget(L, "direction")) > 0.5;
        p.mono = jnum(jget(&in, "monophonic"), 1.0) > 0.5;
        p.choke = (int)jnum(jget(&in, "whichMuteGroup"));
        p.oneShot = jnum(jget(jget(jget(&in, "synthSection"), "ampEnvelope"), "OneShot"), 1.0) > 0.5;
    }
    return true;
}

// MPC 2 (plain XML): small tag scanner, enough for the first layer of each instrument
inline std::string xmlTag(const std::string& s, const char* tag, size_t from, size_t to)
{
    const std::string a = std::string("<") + tag + ">", b = std::string("</") + tag + ">";
    const size_t i = s.find(a, from); if (i == std::string::npos || i >= to) return "";
    const size_t j = s.find(b, i); if (j == std::string::npos || j > to) return "";
    return s.substr(i + a.size(), j - i - a.size());
}
inline bool parseXpmXml(const std::string& s, std::vector<XpmPad>& pads, std::string& name, int bank)
{
    if (s.find("<Instrument") == std::string::npos) return false;
    name = xmlTag(s, "ProgramName", 0, s.size());
    pads.assign(16, XpmPad());
    for (int k = 0; k < 16; ++k)
    {
        const std::string open = "<Instrument number=\"" + std::to_string(bank * 16 + k + 1) + "\"";
        const size_t i = s.find(open); if (i == std::string::npos) continue;
        const size_t j = s.find("</Instrument>", i); if (j == std::string::npos) continue;
        XpmPad& p = pads[(size_t)k];
        p.file = xmlTag(s, "SampleFile", i, j);
        if (p.file.empty()) { const std::string n = xmlTag(s, "SampleName", i, j); if (!n.empty()) p.file = n + ".wav"; }
        p.semis = std::atof(xmlTag(s, "TuneCoarse", i, j).c_str()) + std::atof(xmlTag(s, "TuneFine", i, j).c_str()) / 100.0;
        const std::string pan = xmlTag(s, "Pan", i, j); if (!pan.empty()) p.pan = (std::atof(pan.c_str()) - 0.5) * 2.0;
        p.oneShot = xmlTag(s, "OneShot", i, j) != "False";
        p.choke = std::atoi(xmlTag(s, "MuteGroup", i, j).c_str());
    }
    return true;
}

// any .xpm; bank 0 = pads A01..A16
inline bool readXpm(const std::string& path, std::vector<XpmPad>& pads, std::string& name, int bank = 0)
{
    std::string text;
    if (gunzipFile(path, text)) return parseXpmJson(text, pads, name, bank);
    if (!readFile(path, text)) return false;
    if (text.find('{') != std::string::npos && text.find("SerialisableProgramData") != std::string::npos) return parseXpmJson(text, pads, name, bank);
    return parseXpmXml(text, pads, name, bank);
}

} // namespace tk
