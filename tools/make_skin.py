#!/usr/bin/env python3
"""make_skin.py - builds MPCtakt's "skins/" folder: the SDK's generated UI (from ui.json) plus the WAVE page graphics.

Why: the SDK's gen_ui.py makes the knob pages, but it cannot draw a waveform. This script runs gen_ui.py, then adds to
the tab named WAVE (whose two top rows are left empty in ui.json):
  * 192 film-strip columns: the waveform of the current instrument (bright = played region, grey = outside),
  * 192 transparent film-strip columns on top: the volume envelope over the played region,
  * the Start and End lines on the waveform (XYPad pucks bound to the EDIT-page Start / End parameters, not touchable),
  * two handle rows: "S" above the waveform drags Start, "E" below it drags End (each row moves only its marker),
  * a header with the current instrument and its sample.
It also fills the tab named ENV (top two rows left empty in ui.json) with the SDK's Envelope widget (ADSR), bound to
the EDIT-page Attack / Decay / Sustain / Release and A / D / R Curve parameters: drag its handles to edit the envelope of
the current instrument, release included.
The picture data comes from display parameters that the plugin updates (src/MPCtakt.cpp, updateWave()).
Technique (film-strip columns, XYPad markers, ResetOnGestureEnd touch surface) as in biomassa's driftLoop (MIT);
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

from PIL import Image, ImageDraw

# geometry of the WAVE page (tab area 1280 x 628; the knob rows of gen_ui start at y = 346)
COLS, COLW = 192, 6
WX = 64
HY, HH = 50, 34                      # Start handle row (above the waveform)
WY = HY + HH + 2                     # waveform
WW, WH = COLS * COLW, 210            # 1152 x 210
EY = WY + WH + 2                     # End handle row (below the waveform), ends before the knob rows (y 346)
WLEVELS, ELEVELS = 28, 24            # must match kWLevels / kELevels in src/MPCtakt.cpp
EFRAMES = 1 + ELEVELS * (ELEVELS + 1) // 2
EFH = 72                             # envelope frame height in the PNG (scaled to WH on screen)
HW = 30                              # handle width

BG = "ff141414"
BRIGHT = (0xd3, 0x11, 0x45, 0xff)    # played region (MPC red)
DIM = (0x55, 0x55, 0x5a, 0xff)       # outside the region
ENVC = (0xff, 0xd3, 0x4a, 0xff)      # envelope (amber)
MARK = (0xff, 0xff, 0xff, 0xff)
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
def make_pngs(out):
    wave = Image.new("RGBA", (COLW, WH * 2 * WLEVELS), (0, 0, 0, 0))
    d = ImageDraw.Draw(wave)
    mid = WH // 2
    for f in range(2 * WLEVELS):
        col = BRIGHT if f >= WLEVELS else DIM
        h = f % WLEVELS
        if h == 0:
            continue
        half = max(1, int(round(h / (WLEVELS - 1) * (mid - 3))))
        y0 = f * WH
        d.rectangle([0, y0 + mid - half, COLW - 2, y0 + mid + half], fill=col)
    wave.save(os.path.join(out, "tk_wave.png"))

    # envelope: frame 0 empty, then one frame per segment lo..hi (a column joins its neighbours: continuous curve)
    env = Image.new("RGBA", (COLW, EFH * EFRAMES), (0, 0, 0, 0))
    d = ImageDraw.Draw(env)
    ypos = lambda lv: int(round((EFH - 2) * (1.0 - lv / (ELEVELS - 1))))
    f = 1
    for hi in range(ELEVELS):
        for lo in range(hi + 1):
            y0 = f * EFH
            d.rectangle([1, y0 + ypos(hi), COLW - 2, y0 + ypos(lo) + 1], fill=ENVC)
            f += 1
    env.save(os.path.join(out, "tk_env.png"))

    # handles: "S" points down at the waveform, "E" points up at it
    for name, txt, down in (("tk_hs.png", "S", True), ("tk_he.png", "E", False)):
        im = Image.new("RGBA", (HW, HH), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        if down:
            d.polygon([(0, 0), (HW - 1, 0), (HW - 1, HH - 10), (HW // 2, HH - 1), (0, HH - 10)], fill=MARK)
            ty = 2
        else:
            d.polygon([(HW // 2, 0), (HW - 1, 9), (HW - 1, HH - 1), (0, HH - 1), (0, 9)], fill=MARK)
            ty = 10
        try:
            from PIL import ImageFont
            font = ImageFont.load_default(size=20)
        except Exception:
            font = None
        tw = d.textlength(txt, font=font) if font else 8
        d.text(((HW - tw) / 2, ty - 2), txt, fill=(0x14, 0x14, 0x14, 0xff), font=font)
        im.save(os.path.join(out, name))

    Image.new("RGBA", (3, WH), MARK).save(os.path.join(out, "tk_mark.png"))
    Image.new("RGBA", (2, 2), (0, 0, 0, 0)).save(os.path.join(out, "tk_none.png"))


# ---- main ---------------------------------------------------------------------------------------------------------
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
        wave_tab = None
        for t in tabs:
            if get(t, "tabName") == "WAVE":
                wave_tab = t
        if wave_tab is None:
            sys.exit("ui.json has no page named WAVE")
        comps = get(get(wave_tab, "componentDefinition"), "componentsData")

        add = [image("wave bg", BG, "%d %d %d %d" % (WX, WY, WW, WH))]
        add.append(label("wave inst", "Value", prm("Cur Inst"), "%d 2 600 46" % WX, 32.0, "ffffffff"))
        add.append(image("handle rows", "ff1a1a1a", "%d %d %d %d" % (WX - HW // 2, HY, WW + HW, HH)))
        add.append(image("handle rows 2", "ff1a1a1a", "%d %d %d %d" % (WX - HW // 2, EY, WW + HW, HH)))
        for c in range(COLS):
            add.append(strip("wc%03d" % c, "tk_wave.png", 2 * WLEVELS, prm("WC%03d" % c), "%d %d %d %d" % (WX + c * COLW, WY, COLW, WH)))
        for c in range(COLS):
            add.append(strip("ec%03d" % c, "tk_env.png", EFRAMES, prm("EC%03d" % c), "%d %d %d %d" % (WX + c * COLW, WY, COLW, WH)))
        # markers: a 3 px puck in a pad 3 px wider than the waveform puts the line's left edge at value * width
        add.append(xypad("mark start", prm("Start"), FIXED_MID, "tk_mark.png", "%d %d %d %d" % (WX - 1, WY, WW + 3, WH)))
        add.append(xypad("mark end", prm("End"), FIXED_MID, "tk_mark.png", "%d %d %d %d" % (WX - 2, WY, WW + 3, WH)))
        # the waveform itself does not react to touch (a pad bound to fixed values takes the touches)
        add.append(xypad("wave guard", GUARD, GUARD, "tk_none.png", "%d %d %d %d" % (WX - 2, WY, WW + 4, WH)))
        # handles: a pad as wide as the waveform plus the handle, so the handle's centre sits on value * width
        add.append(xypad("handle start", prm("Start"), FIXED_MID, "tk_hs.png", "%d %d %d %d" % (WX - HW // 2, HY, WW + HW, HH)))
        add.append(xypad("handle end", prm("End"), FIXED_MID, "tk_he.png", "%d %d %d %d" % (WX - HW // 2, EY, WW + HW, HH)))
        comps.extend(add)

        env_tab = None
        for t in tabs:
            if get(t, "tabName") == "ENV":
                env_tab = t
        if env_tab is not None:
            ec = get(get(env_tab, "componentDefinition"), "componentsData")
            env = Pairs([
                ("version", 1), ("envelopeType", "ADSR"), ("envelopeStyle", "WithHeader"), ("envelopeName", "AMP ENV"),
                ("backgroundColour", "ff141414"), ("scaleColour", "ff3a3a3a"), ("lineColour", "ffffd34a"),
                ("fillColour", "40ffd34a"), ("highlightColour", "ffffffff"), ("lineWidth", 3), ("handleWidth", 26),
                ("handleHeight", 26), ("handleShape", "Circle"), ("handleLineWidth", 2), ("handleLineColour", "ffffffff"),
                ("handleFillColour", "ff1e1d1e"), ("handleTextColour", "ffffffff"), ("handleLineWidthOnPressed", 3),
                ("handleLineColourOnPressed", "ffffffff"), ("handleFillColourOnPressed", "ffd31145"),
                ("handleTextColourOnPressed", "ffffffff"), ("handleArrowLineColourOnPressed", "ffffffff"),
                ("handleArrowFillColourOnPressed", "ffd31145"),
                ("attackHandle", prm("Attack")), ("decayHandle", prm("Decay")), ("sustainHandle", prm("Sustain")),
                ("releaseHandle", prm("Release")),
                ("attackShapeHandle", prm("A Curve")), ("decayShapeHandle", prm("D Curve")), ("releaseShapeHandle", prm("R Curve")),
                ("forceHideShapeHandles", False), ("forceCurveShape", 0.5), ("curveType", "Quadratic")])
            ec.append(label("env inst", "Value", prm("Cur Inst"), "%d 2 600 46" % WX, 32.0, "ffffffff"))
            ec.append(entry("amp env", "Envelope", env, "%d 50 %d 282" % (WX, WW)))
            print("ENV tab: Envelope widget added")

        with open(tui_path, "w", encoding="utf-8") as f:
            f.write(dump(tui) + "\n")
        make_pngs(tmp)

        skins = os.path.join(project, "skins")
        if os.path.isdir(skins):
            shutil.rmtree(skins)
        shutil.copytree(tmp, skins)
        print("skins/ written: %d components added to the WAVE tab" % len(add))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
