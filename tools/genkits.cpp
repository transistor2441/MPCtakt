// tools/genkits: writes the demo kits made by the MPCtakt sound generator (src/tk_synth.h).
//   genkits <Content folder> [kits per style]
// Samples: <Content>/Samples/Gen/<Style>/<Style> NN <Key>/PP <Name>.wav
// Kits:    <Content>/Kits/Bank 1SS <Style>/0NN <Style> NN <Key>.json   (sample paths relative to the samples folder)
#include "../src/tk_synth.h"
#include <cstdio>
#include <string>
#include <sys/stat.h>

using namespace tk::syn;

static void mkdirs(const std::string& p)
{
    std::string cur;
    for (size_t i = 0; i < p.size(); ++i) { cur += p[i]; if (p[i] == '/' && i > 0) mkdir(cur.c_str(), 0755); }
    mkdir(p.c_str(), 0755);
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: genkits <Content folder> [kits per style]\n"); return 1; }
    const std::string content = argv[1];
    const int perStyle = argc > 2 ? std::atoi(argv[2]) : 5;
    const int styles[] = {syTechno, syHardtek, syTrance, syDnb, syDub, syAmbient, syHipHop};
    const int sr = 44100;
    size_t bytes = 0; int files = 0;
    for (int si = 0; si < 7; ++si)
    {
        const int st = styles[si];
        std::string sname = styleName(st);
        const std::string bankDir = content + "/Kits/Bank " + std::to_string(100 + si) + " " + sname;
        mkdirs(bankDir);
        for (int k = 1; k <= perStyle; ++k)
        {
            const uint32_t seed = (uint32_t)(st * 1000 + k * 37 + 7);
            const int root = rootFor(seed);
            char kitName[96]; std::snprintf(kitName, sizeof kitName, "%s %02d %s", sname.c_str(), k, keyName(root));
            const std::string rel = "Gen/" + sname + "/" + kitName;
            mkdirs(content + "/Samples/" + rel);
            std::string js = "{\n  \"format\": \"MPCtakt kit\",\n  \"version\": 1,\n  \"name\": \"" + std::string(kitName) + "\",\n  \"instruments\": [\n";
            for (int p = 0; p < 16; ++p)
            {
                const int type = defaultType(st, p);
                Sound s = render(type, st, seed + (uint32_t)p * 7919u, sr, root);
                char fn[128]; std::snprintf(fn, sizeof fn, "%02d %s.wav", p + 1, s.name.c_str());
                const std::string path = content + "/Samples/" + rel + "/" + fn;
                if (!writeWav(path, s, sr)) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); return 1; }
                bytes += s.l.size() * (s.r.empty() ? 2 : 4); ++files;
                const int choke = (type == stHatO || type == stHatC) ? 1 : 0;
                // sends that suit the style: echoes on dub chords and stabs, reverb on ambient / trance pads and chords
                float sdly = 0, srev = 0;
                if (st == syDub && (type == stChord || type == stStab || type == stRim || type == stFx)) sdly = 35;
                if ((st == syAmbient || st == syTrance) && (type == stPad || type == stChord || type == stPerc)) srev = 35;
                if (st == syAmbient && type == stSnare) srev = 30;
                char ins[1024];
                std::snprintf(ins, sizeof ins,
                    "    { \"sample\": \"%s/%s\", \"level\": %.2f, \"pitch\": 0, \"start\": 0, \"end\": 1, \"attack\": 0, \"decay\": 300, "
                    "\"sus_level\": 1, \"sus_time\": \"inf\", \"release\": 30, \"reverse\": false, \"mode\": \"%s\", "
                    "\"a_curve\": 0, \"d_curve\": 0.5, \"r_curve\": 0.5, \"gain\": 0, \"pan\": 0, \"choke\": %d, \"mono\": false, "
                    "\"sdly\": %.0f, \"srev\": %.0f }%s\n",
                    rel.c_str(), fn, s.level, s.gate ? "Gate" : "One Shot", choke, sdly, srev, p < 15 ? "," : "");
                js += ins;
            }
            // shared effects for the style (Kit FX): delay in time, reverb size
            const bool dub = st == syDub, amb = st == syAmbient;
            // reverb type per style: Room 0, Hall 1, Plate 2, Spring 3, Shimmer 4
            static const int kRevOf[kNumStyles] = {2, 0, 1, 2, 3, 4, 0, 1, 2, 0};
            char fx[512];
            std::snprintf(fx, sizeof fx,
                "  ],\n  \"effects\": { \"dlytime\": %d, \"dlyfb\": %d, \"dlyping\": 1, \"dlylevel\": 70, \"revsize\": %d, \"revlevel\": 70, \"dlysync\": 1, \"revtype\": %d }\n}\n",
                dub ? 7 : 8, dub ? 65 : 35, amb ? 85 : st == syTrance ? 65 : 45, kRevOf[st]);
            js += fx;
            char kf[160]; std::snprintf(kf, sizeof kf, "/%03d %s.json", k, kitName);
            FILE* f = std::fopen((bankDir + kf).c_str(), "wb");
            if (!f) { std::fprintf(stderr, "cannot write kit\n"); return 1; }
            std::fwrite(js.data(), 1, js.size(), f); std::fclose(f);
            std::printf("%s (%s)\n", kitName, bankDir.c_str());
        }
    }
    std::printf("%d samples, %.1f MB\n", files, bytes / 1048576.0);
    return 0;
}
