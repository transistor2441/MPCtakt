#!/usr/bin/env python3
"""make_skin.py - builds MPCtakt's "skins/" folder: the SDK's generated UI (from ui.json) plus the WAVE and ENV pictures.

Why: the SDK's gen_ui.py makes the knob pages, but it cannot draw a waveform. This script runs gen_ui.py, then adds to
the tabs WAVE and ENV (their two top knob rows are left empty in ui.json):
  * WAVE: the current instrument's file (red = played region, grey = outside), its volume envelope (amber, A/D/S),
    the Start / End lines, handles S and E below the picture;
  * ENV: the sound as it is played (time axis, backwards with Reverse) and the whole envelope with its release,
    handles A / D / R below, and on the right the strips Sus and A / D / R curve;
  * on both: a zoom strip above the picture (finger down on the point to keep, slide right to zoom in, left to zoom
    out) and a strip right of the picture (slide up: taller waveform).
Each handle row and strip has its own touch surface (ResetOnGestureEnd), so a touch is never ambiguous. The plugin moves
a handle only when the finger lands on it, then the handle follows the finger.
The picture data comes from display parameters that the plugin updates (src/MPCtakt.cpp, updateWave()).
Technique (film-strip columns, XYPad pucks, ResetOnGestureEnd touch surfaces) as in biomassa's driftLoop (MIT);
this file is a new implementation.

Usage (from the SDK root), whenever ui.json or the parameter list changes:
    python3 tools/build.py plugins/MPCtakt                 # writes plugins/MPCtakt/build/params.json
    python3 plugins/MPCtakt/tools/make_skin.py .           # writes plugins/MPCtakt/skins/
    python3 tools/build.py plugins/MPCtakt                 # now copies skins/ into the plugin
Needs Python 3.9+ and Pillow.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont

# geometry of both pages (tab area 1280 x 628; the knob rows of gen_ui start at y = 346, Q-Link frames at y = 336)
COLS, COLW = 192, 5
GX, GW = 64, COLS * COLW             # picture: x 64..1024
ZY, ZH = 42, 26                      # zoom strip above the picture
GY, GH = 70, 170                     # picture
RH = 28                              # handle rows below the picture
ROWS_Y = [GY + GH + 2, GY + GH + 32, GY + GH + 62]   # 242, 272, 302
YZX, YZW = GX + GW + 8, 34           # waveform-height strip right of the picture
VX = [1078, 1128, 1178, 1228]        # ENV: y strips Sus, A curve, D curve, R curve
VW = 40
HW = 28                              # x handle width (and height)
VH = 12                              # y handle height
WLEVELS, ELEVELS = 28, 24            # must match kWLevels / kELevels in src/MPCtakt.cpp
EFRAMES = 1 + ELEVELS * (ELEVELS + 1) // 2
EFH = 72                             # envelope frame height in the PNG (scaled on screen)

BG = "ff141414"
ROWBG = "ff1a1a1a"
STRIPBG = "ff232326"
BRIGHT = (0xd3, 0x11, 0x45, 0xff)    # played region (MPC red)
DIM = (0x55, 0x55, 0x5a, 0xff)       # outside the region
ENVC = (0xff, 0xd3, 0x4a, 0xff)      # envelope (amber)
MARK = (0xff, 0xff, 0xff, 0xff)
CURVEC = (0x7f, 0xd4, 0xff, 0xff)    # curve handles (light blue)
GUARD = ("Fixed/displayRange 0 1 valueRange 0 1 fineIncrement 0 coarseIncrement 0 defaultValue 0 "
         "displayString '' name '' value 0")
FIXED_MID = ("Fixed/displayRange 0 1 valueRange 0 1 fineIncrement 0 coarseIncrement 0 defaultValue 0.5 "
             "displayString '' name '' value 0.5")


# ---- JSON that keeps duplicate keys (the MPC's files have some; Python's dict would drop them) -----------------------
class Pairs(list):
    pass


def load_pairs(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f, object_pairs_hook=Pairs)


def dump(o, ind=0):
    sp = "  " * ind
    if isinstance(o, Pairs):
        if not o:
            return "{}"
        return "{\n" + ",\n".join("%s  %s: %s" % (sp, json.dumps(k), dump(v, ind + 1)) for k, v in o) + "\n" + sp + "}"
    if isinstance(o, dict):
        return dump(Pairs(o.items()), ind)
    if isinstance(o, list):
        if not o:
            return "[]"
        return "[\n" + ",\n".join(sp + "  " + dump(v, ind + 1) for v in o) + "\n" + sp + "]"
    return json.dumps(o)


def get(p, key):
    for k, v in p:
        if k == key:
            return v
    raise KeyError(key)


# ---- component helpers --------------------------------------------------------------------------------------------
def P(d):
    """dict -> Pairs, recursively (key order kept)"""
    if isinstance(d, Pairs):
        return Pairs((k, P(v)) for k, v in d)
    if isinstance(d, dict):
        return Pairs((k, P(v)) for k, v in d.items())
    if isinstance(d, list):
        return [P(v) for v in d]
    return d


def entry(name, wtype, data, rect):
    return P({"version": 2, "componentData": {"version": 1, "name": name, "type": wtype, "data": data},
              "handle remapping": {"version": 1, "map": []},
              "bounds": {"version": 1, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Show",
                         "whenVisible": "Always", "boundsType": "Absolute", "bounds": rect}})


def text_label(name, text, rect, height=24.0, colour="ffbdbdbd"):
    return entry(name, "Label", {"version": 1, "textStyle": {"version": 1, "font": {"version": 1, "name": "Titillium Web",
                                                                                "style": "Regular", "height": float(height)},
                                                          "colour": colour, "justification": "left verticallyCentred",
                                                          "case": "Original"},
                                "type": "Text", "handleName": "Data", "text": text}, rect)


def image(name, colour, rect, img=""):
    return entry(name, "Image", {"version": 2, "imageType": "Regular", "colour": colour, "image": img}, rect)


def strip(name, img, frames, handle, rect):
    return entry(name, "Image", {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": img,
                                 "numFrames": frames, "handleName": handle}, rect)


def xypad(name, xh, yh, img, rect):
    return entry(name, "XYPad", {"version": 1, "xPositionHandle": xh, "yPositionHandle": yh, "image": img}, rect)


def label(name, kind, handle, rect, height, colour):
    return entry(name, "Label", {"version": 1, "textStyle": {"version": 1, "font": {"version": 1, "name": "Titillium Web",
                                                                                 "style": "Regular", "height": float(height)},
                                                           "colour": colour, "justification": "left verticallyCentred",
                                                           "case": "Original"},
                                 "type": kind, "handleName": handle}, rect)


# ---- pictures -----------------------------------------------------------------------------------------------------
def font(size):
    try:
        return ImageFont.load_default(size=size)
    except Exception:
        return None


def make_pngs(out):
    wave = Image.new("RGBA", (COLW, GH * 2 * WLEVELS), (0, 0, 0, 0))
    d = ImageDraw.Draw(wave)
    mid = GH // 2
    for f in range(2 * WLEVELS):
        col = BRIGHT if f >= WLEVELS else DIM
        h = f % WLEVELS
        if h == 0:
            continue
        half = max(1, int(round(h / (WLEVELS - 1) * (mid - 3))))
        y0 = f * GH
        d.rectangle([0, y0 + mid - half, COLW - 2, y0 + mid + half], fill=col)
    wave.save(os.path.join(out, "tk_wave.png"))

    env = Image.new("RGBA", (COLW, EFH * EFRAMES), (0, 0, 0, 0))
    d = ImageDraw.Draw(env)
    ypos = lambda lv: int(round((EFH - 2) * (1.0 - lv / (ELEVELS - 1))))
    f = 1
    for hi in range(ELEVELS):
        for lo in range(hi + 1):
            y0 = f * EFH
            d.rectangle([0, y0 + ypos(hi), COLW - 1, y0 + ypos(lo) + 1], fill=ENVC)
            f += 1
    env.save(os.path.join(out, "tk_env.png"))

    Image.new("RGBA", (3, GH), MARK).save(os.path.join(out, "tk_mark.png"))
    Image.new("RGBA", (2, 2), (0, 0, 0, 0)).save(os.path.join(out, "tk_none.png"))

    # x handles below the picture: a tab pointing up at it, with its letter
    for name, txt, col in (("tk_hs.png", "S", MARK), ("tk_he.png", "E", MARK), ("tk_ha.png", "A", ENVC),
                           ("tk_hd.png", "D", ENVC), ("tk_hr.png", "R", ENVC)):
        im = Image.new("RGBA", (HW, HW), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.polygon([(HW // 2, 0), (HW - 1, 8), (HW - 1, HW - 1), (0, HW - 1), (0, 8)], fill=col)
        fn = font(18)
        tw = d.textlength(txt, font=fn) if fn else 8
        d.text(((HW - tw) / 2, 7), txt, fill=(0x14, 0x14, 0x14, 0xff), font=fn)
        im.save(os.path.join(out, name))
    # y handles on the right: a bar with a notch pointing left at the picture
    for name, col in (("tk_vs.png", ENVC), ("tk_vc.png", CURVEC)):
        im = Image.new("RGBA", (VW, VH), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.rectangle([6, 2, VW - 1, VH - 3], fill=col)
        d.polygon([(0, VH // 2), (6, 0), (6, VH - 1)], fill=col)
        im.save(os.path.join(out, name))
    # zoom strips: a faint gradient with arrows, so they read as controls
    zx = Image.new("RGBA", (GW, ZH), (0x23, 0x23, 0x26, 0xff))
    d = ImageDraw.Draw(zx)
    fn = font(16)
    d.text((8, 4), "< zoom -", fill=(0x9a, 0x9a, 0x9e, 0xff), font=fn)
    d.text((GW - 78, 4), "zoom + >", fill=(0x9a, 0x9a, 0x9e, 0xff), font=fn)
    zx.save(os.path.join(out, "tk_zx.png"))
    zy = Image.new("RGBA", (YZW, GH), (0x23, 0x23, 0x26, 0xff))
    d = ImageDraw.Draw(zy)
    d.polygon([(YZW // 2, 6), (YZW - 8, 20), (8, 20)], fill=(0x9a, 0x9a, 0x9e, 0xff))
    d.polygon([(YZW // 2, GH - 6), (YZW - 8, GH - 20), (8, GH - 20)], fill=(0x9a, 0x9a, 0x9e, 0xff))
    zy.save(os.path.join(out, "tk_zy.png"))


# ---- the two pages -----------------------------------------------------------------------------------------------
def rect(x, y, w, h):
    return "%d %d %d %d" % (x, y, w, h)


def touch_pad(prm, pad, r):
    return xypad("touch %02d" % pad, "ResetOnGestureEnd/" + prm("T%02d X" % pad), "ResetOnGestureEnd/" + prm("T%02d Y" % pad),
                 "tk_none.png", r)


def picture(prm, wave_names, env_names, extra_lines):
    """the picture, its zoom strips and the guard; extra_lines = [(handle name)] for marker lines"""
    c = [image("zoom strip", "0", rect(GX, ZY, GW, ZH), "tk_zx.png"),
         image("picture bg", BG, rect(GX, GY, GW, GH)),
         image("height strip", "0", rect(YZX, GY, YZW, GH), "tk_zy.png")]
    for k in range(COLS):
        c.append(strip("w%03d" % k, "tk_wave.png", 2 * WLEVELS, prm(wave_names % k), rect(GX + k * COLW, GY, COLW, GH)))
    for k in range(COLS):
        c.append(strip("e%03d" % k, "tk_env.png", EFRAMES, prm(env_names % k), rect(GX + k * COLW, GY, COLW, GH)))
    for i, h in enumerate(extra_lines):   # 3 px line: a pad 3 px wider than the picture puts its left edge at value * width
        c.append(xypad("line %d" % i, prm(h), FIXED_MID, "tk_mark.png", rect(GX - 1 - i % 2, GY, GW + 3, GH)))
    c.append(xypad("picture guard", GUARD, GUARD, "tk_none.png", rect(GX - 2, GY, GW + 4, GH)))   # the picture takes no touch
    return c


def x_rows(prm, rows, first_pad):
    """rows = [(letter, handle param, image)] below the picture"""
    c = []
    for i, (txt, h, img) in enumerate(rows):
        y = ROWS_Y[i]
        c.append(image("row bg %s" % txt, ROWBG, rect(GX - HW // 2, y, GW + HW, RH)))
        c.append(text_label("row %s" % txt, txt, rect(8, y, 50, RH)))
        c.append(xypad("handle %s" % txt, prm(h), FIXED_MID, img, rect(GX - HW // 2, y, GW + HW, RH)))
    for i in range(len(rows)):
        c.append(touch_pad(prm, first_pad + i, rect(GX, ROWS_Y[i], GW, RH)))
    return c


def page_common(prm, first_pad):
    return [label("inst", "Value", prm("Cur Inst"), rect(GX, 2, 600, 38), 30.0, "ffffffff"),
            text_label("zoom label", "zoom", rect(8, ZY, 54, ZH), 20.0),
            text_label("height label", "Y", rect(YZX + 10, ROWS_Y[0], 30, RH), 20.0)]


def page_wave(prm):
    c = page_common(prm, 0)
    c += picture(prm, "WC%03d", "EC%03d", ["H Start", "H End"])
    c += x_rows(prm, [("S", "H Start", "tk_hs.png"), ("E", "H End", "tk_he.png")], 2)
    c.append(touch_pad(prm, 0, rect(GX, ZY, GW, ZH)))
    c.append(touch_pad(prm, 1, rect(YZX, GY, YZW, GH)))
    return c


def page_env(prm):
    c = page_common(prm, 4)
    c += picture(prm, "GW%03d", "GE%03d", [])
    c += x_rows(prm, [("A", "H Attack", "tk_ha.png"), ("D", "H Decay", "tk_hd.png"), ("R", "H Release", "tk_hr.png")], 6)
    c.append(touch_pad(prm, 4, rect(GX, ZY, GW, ZH)))
    c.append(touch_pad(prm, 5, rect(YZX, GY, YZW, GH)))
    for i, (txt, h, img) in enumerate((("Sus", "Sustain", "tk_vs.png"), ("A~", "A Curve", "tk_vc.png"),
                                       ("D~", "D Curve", "tk_vc.png"), ("R~", "R Curve", "tk_vc.png"))):
        x = VX[i]
        c.append(image("strip bg %d" % i, STRIPBG, rect(x, GY, VW, GH)))
        if i > 0:   # the middle of a curve strip = linear
            c.append(image("strip mid %d" % i, "ff4a4a4e", rect(x, GY + GH // 2, VW, 1)))
        c.append(text_label("strip label %d" % i, txt, rect(x + 2, ROWS_Y[0], VW + 8, RH), 20.0))
        # puck pad VH taller than the strip, so the puck's centre sits on value * height (1 = top)
        c.append(xypad("strip handle %d" % i, FIXED_MID, prm(h), img, rect(x, GY - VH // 2, VW, GH + VH)))
        c.append(touch_pad(prm, 9 + i, rect(x, GY, VW, GH)))
    return c


def main():
    sdk = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".")
    project = os.path.join(sdk, "plugins", "MPCtakt")
    params_json = os.path.join(project, "build", "params.json")
    if not os.path.isfile(params_json):
        sys.exit("build/params.json is missing: run  python3 tools/build.py plugins/MPCtakt  first")
    params = json.load(open(params_json, encoding="utf-8"))["params"]
    idx = {p["name"]: p["index"] for p in params}

    def prm(name):
        return "Parameter %d" % idx[name]

    tmp = tempfile.mkdtemp(prefix="mpctakt-skin-")
    try:
        subprocess.check_call([sys.executable, os.path.join(sdk, "tools", "gen_ui.py"), "--params", params_json,
                               "--ui", os.path.join(project, "ui.json"), "--out", tmp,
                               "--kit-cache", os.path.join(project, "build")])
        tui_path = os.path.join(tmp, "TUI.json")
        tui = load_pairs(tui_path)
        tabs = get(get(tui, "pageData"), "tabs")
        done = []
        for t in tabs:
            name = get(t, "tabName")
            if name in ("WAVE", "ENV"):
                comps = get(get(t, "componentDefinition"), "componentsData")
                add = page_wave(prm) if name == "WAVE" else page_env(prm)
                comps.extend(P(add))
                done.append("%s +%d" % (name, len(add)))
        if len(done) != 2:
            sys.exit("ui.json needs pages named WAVE and ENV")
        with open(tui_path, "w", encoding="utf-8") as f:
            f.write(dump(tui) + "\n")
        make_pngs(tmp)
        skins = os.path.join(project, "skins")
        if os.path.isdir(skins):
            shutil.rmtree(skins)
        shutil.copytree(tmp, skins)
        print("skins/ written: " + ", ".join(done))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
