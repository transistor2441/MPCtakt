#!/usr/bin/env python3
"""make_skin.py - builds MPCtakt's "skins/" folder: the SDK's generated UI (from ui.json) plus the WAVE and ENV pictures.

Why: the SDK's gen_ui.py makes the knob pages, but it cannot draw a waveform. This script runs gen_ui.py, then adds to
the tabs WAVE and VOL ENV (their two top knob rows are left empty in ui.json):
  * WAVE: the current instrument's file on a time axis (Pitch stretches / squeezes it; red = played region, grey =
    outside), its volume envelope (amber), the Start / End lines, the end of the sustain (amber line), handles S and E
    on one row below the picture;
  * VOL ENV: the sound as it is played (time axis, backwards with Reverse) and the whole envelope with its release,
    handles A / D / S (end of the sustain) / R on one row below, and on the right the strips S (sustain level) and
    A / D / R curve;
  * on both: a zoom strip above the picture (finger down on the point to keep, slide right to zoom in, left to zoom
    out) and a strip right of the picture (slide up: taller waveform).
Each handle row and strip has its own touch surface (ResetOnGestureEnd). The plugin moves the handle nearest to where
the finger lands (if it lands near one), then the handle follows the finger.
The MPC does not draw static Text labels, so every fixed text (letters, "zoom", strip names, scales) is drawn into the
PNG images; only values (dB, instrument) are Value labels.
The picture data comes from display parameters that the plugin updates (src/MPCtakt.cpp, updateWave()).
Technique (film-strip columns, XYPad pucks, ResetOnGestureEnd touch surfaces) as in biomassa's driftLoop (MIT);
this file is a new implementation.

Usage (from the SDK root), whenever ui.json or the parameter list changes:
    python3 tools/build.py plugins/MPCtakt                 # writes plugins/MPCtakt/build/params.json
    python3 plugins/MPCtakt/tools/make_skin.py .           # writes plugins/MPCtakt/skins/
    python3 tools/build.py plugins/MPCtakt                 # now copies skins/ into the plugin
Needs Python 3.9+ and Pillow.
"""
import copy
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
GY, GH = 70, 228                     # picture: y 70..298
RH = 34                              # the handle row below the picture (0.17: one row per page)
ROW_Y = GY + GH + 2                  # 300..334
YZX, YZW = GX + GW + 8, 34           # waveform-height strip right of the picture
VX = [1076, 1127, 1178, 1229]        # VOL ENV: y strips Sustain, A curve, D curve, R curve
VW = 46
HW = 34                              # x handle width (and height)
VH = 20                              # y handle height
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
TXT = (0xc8, 0xc8, 0xcc, 0xff)       # fixed texts drawn into images
DARK = (0x14, 0x14, 0x14, 0xff)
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


def set_(p, key, value):
    for i, (k, v) in enumerate(p):
        if k == key:
            p[i] = (k, value)
            return
    raise KeyError(key)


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
def font(size, bold=True):
    for f in (("DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf"), "/usr/share/fonts/truetype/dejavu/" +
              ("DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf")):
        try:
            return ImageFont.truetype(f, size)
        except Exception:
            pass
    try:
        return ImageFont.load_default(size=size)
    except Exception:
        return None


def text_png(out, name, text, w, h, size, colour=TXT, bg=(0, 0, 0, 0), align="left"):
    """a fixed text as a PNG (the MPC does not draw static Text labels)"""
    im = Image.new("RGBA", (w, h), bg)
    d = ImageDraw.Draw(im)
    fn = font(size)
    tw = d.textlength(text, font=fn)
    bb = d.textbbox((0, 0), text, font=fn)
    x = {"left": 2, "centre": (w - tw) / 2, "right": w - tw - 2}[align]
    d.text((x, (h - (bb[3] + bb[1])) / 2), text, fill=colour, font=fn)
    im.save(os.path.join(out, name))


def button_png(out, name, text, w, h, pressed=False):
    """a push button: rounded key with its name (0.28); pressed (0.29): MPC red, lit outline"""
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    fill = BRIGHT if pressed else (0x3a, 0x3a, 0x40, 0xff)
    edge = (0xff, 0xff, 0xff, 0xff) if pressed else (0x8a, 0x8a, 0x92, 0xff)
    d.rounded_rectangle([1, 1, w - 2, h - 2], radius=12, fill=fill, outline=edge, width=3)
    fn = font(20 if len(text) > 10 else 23 if len(text) > 7 else 26)
    tw = d.textlength(text, font=fn)
    bb = d.textbbox((0, 0), text, font=fn)
    d.text(((w - tw) / 2, (h - (bb[3] + bb[1])) / 2), text, fill=(0xf0, 0xf0, 0xf0, 0xff), font=fn)
    im.save(os.path.join(out, name))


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
    Image.new("RGBA", (3, GH), ENVC).save(os.path.join(out, "tk_marka.png"))   # end of the sustain
    Image.new("RGBA", (3, GH), (0x4c, 0xe0, 0x6a, 0xff)).save(os.path.join(out, "tk_markp.png"))   # playhead (0.26)
    Image.new("RGBA", (2, 2), (0, 0, 0, 0)).save(os.path.join(out, "tk_none.png"))

    # x handles below the picture: a tab pointing up at it, with its letter
    for name, txt, col in (("tk_hs.png", "S", MARK), ("tk_he.png", "E", MARK), ("tk_ha.png", "A", ENVC),
                           ("tk_hd.png", "D", ENVC), ("tk_hsu.png", "S", ENVC), ("tk_hr.png", "R", ENVC)):
        im = Image.new("RGBA", (HW, HW), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.polygon([(HW // 2, 0), (HW - 1, 9), (HW - 1, HW - 1), (0, HW - 1), (0, 9)], fill=col)
        fn = font(20)
        tw = d.textlength(txt, font=fn)
        d.text(((HW - tw) / 2, 9), txt, fill=DARK, font=fn)
        im.save(os.path.join(out, name))
    # y handles on the right: a bar with a notch pointing left at the picture, and its letter
    for name, txt, col in (("tk_vs.png", "S", ENVC), ("tk_va.png", "A", CURVEC), ("tk_vd.png", "D", CURVEC),
                           ("tk_vr.png", "R", CURVEC)):
        im = Image.new("RGBA", (VW, VH), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.rectangle([8, 1, VW - 1, VH - 2], fill=col)
        d.polygon([(0, VH // 2), (8, 0), (8, VH - 1)], fill=col)
        fn = font(15)
        tw = d.textlength(txt, font=fn)
        d.text((8 + (VW - 8 - tw) / 2, 1), txt, fill=DARK, font=fn)
        im.save(os.path.join(out, name))
    # MIDI page: the fixed CC tables (must match tableSync() / tableSyncDt() in src/MPCtakt.cpp); 0.29: both maps
    tab = [("Sample", 14, 19), ("Level", 7, 89), ("Pitch", 18, 16), ("Start", 16, 20), ("End", 17, 21),
           ("Attack", 20, 79), ("Decay", 21, 81), ("Sus Level", 22, 82), ("Sus Time", 23, 80), ("Release", 24, 83),
           ("Gain", 19, 23), ("Pan", 10, 90), ("Mute", 9, 94), ("Solo", 15, 84), ("Reverse", 28, 17),
           ("Mode", 29, 85), ("Choke", 30, 86), ("Mono", 31, 87), ("A Curve", 25, 88), ("D Curve", 26, 91),
           ("R Curve", 27, 92)]
    YEL, CYA = (0xff, 0xd3, 0x4a, 0xff), (0x7f, 0xd4, 0xff, 0xff)
    im = Image.new("RGBA", (1200, 250), (0x23, 0x23, 0x26, 0xff))
    d = ImageDraw.Draw(im)
    d.text((16, 6), "CC Map:", fill=TXT, font=font(18))
    d.text((108, 6), "MPCtakt", fill=YEL, font=font(18))
    d.text((204, 6), "/ Digitakt", fill=CYA, font=font(18))
    d.text((310, 6), "  CC Target Channel: MIDI channel n = pad n;  Cur Pad: the pad shown by EDIT", fill=TXT, font=font(18, bold=False))
    for i, (nm, a, b) in enumerate(tab):
        col, row = i // 7, i % 7
        x, y = 16 + col * 400, 32 + row * 24
        d.text((x, y), nm, fill=(0xff, 0xff, 0xff, 0xff), font=font(19, bold=False))
        d.text((x + 150, y), "%d" % a, fill=YEL, font=font(19))
        d.text((x + 215, y), "%d" % b, fill=CYA, font=font(19))
    # 0.30: effects
    y = 204
    xx = 16
    for nm, a, b in (("F Type", 70, 76), ("Cutoff", 74, 74), ("Reso", 71, 75), ("Drive", 75, 57)):
        d.text((xx, y), nm, fill=(0xff, 0xff, 0xff, 0xff), font=font(18, bold=False)); xx += d.textlength(nm, font=font(18, bold=False)) + 8
        d.text((xx, y), "%d" % a, fill=YEL, font=font(18)); xx += 34
        d.text((xx, y), "%d" % b, fill=CYA, font=font(18)); xx += 52
    d.text((xx, y), "EQ 33-48: band 1..4 type, freq, width, gain", fill=(0xff, 0xff, 0xff, 0xff), font=font(18, bold=False))
    d.text((16, 226), "LFO 1 102-109, LFO 2 110-117: speed, mult, fade, dest, wave, phase, mode, depth.   CC 0 / 32 = Bank Select.",
           fill=TXT, font=font(16, bold=False))
    im.save(os.path.join(out, "tk_cctable.png"))
    # page BROWSE
    im = Image.new("RGBA", (BW, BRH * BROWS), (0x1a, 0x1a, 0x1c, 0xff))
    d = ImageDraw.Draw(im)
    for k in range(1, BROWS):
        d.line([(0, BRH * k), (BW, BRH * k)], fill=(0x2a, 0x2a, 0x2e, 0xff))
    im.save(os.path.join(out, "tk_brbg.png"))
    Image.new("RGBA", (BW, 34), (0x2f, 0x5f, 0xb0, 0xff)).save(os.path.join(out, "tk_brsel.png"))
    im = Image.new("RGBA", (1260 - BX - BW - 16, BRH * BROWS), (0x26, 0x26, 0x2a, 0xff))
    d = ImageDraw.Draw(im)
    for k in range(1, BROWS):
        d.line([(0, BRH * k), (im.width, BRH * k)], fill=(0x34, 0x34, 0x38, 0xff))
    im.save(os.path.join(out, "tk_brplaces.png"))
    # page BROWSE 2
    im = Image.new("RGBA", (LW2, BRH * BROWS), (0x1a, 0x1a, 0x1c, 0xff))
    d = ImageDraw.Draw(im)
    for k in range(1, BROWS):
        d.line([(0, BRH * k), (LW2, BRH * k)], fill=(0x2a, 0x2a, 0x2e, 0xff))
    im.save(os.path.join(out, "tk_brbg2.png"))
    Image.new("RGBA", (LW2, 34), (0x2f, 0x5f, 0xb0, 0xff)).save(os.path.join(out, "tk_brsel2.png"))
    im = Image.new("RGBA", (GCW * 4, GCH * 4), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for i in range(16):
        col, row_top = i % 4, 3 - i // 4
        x, y = GCW * col, GCH * row_top
        d.rounded_rectangle([x + 3, y + 3, x + GCW - 4, y + GCH - 4], radius=6, fill=(0x2a, 0x2a, 0x30, 0xff), outline=(0x44, 0x44, 0x4c, 0xff))
    im.save(os.path.join(out, "tk_grid.png"))
    im = Image.new("RGBA", (GCW, GCH), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([1, 1, GCW - 2, GCH - 2], radius=7, fill=(0x2f, 0x5f, 0xb0, 0xff), outline=(0xff, 0xd3, 0x4a, 0xff), width=2)
    im.save(os.path.join(out, "tk_gridcur.png"))
    im = Image.new("RGBA", (104, 33), (0x3a, 0x3a, 0x40, 0xff))
    d = ImageDraw.Draw(im)
    d.polygon([(10, 16), (24, 6), (24, 26)], fill=(0xff, 0xff, 0xff, 0xff))
    d.text((32, 4), "UP", fill=(0xff, 0xff, 0xff, 0xff), font=font(21))
    im.save(os.path.join(out, "tk_brup.png"))
    # fixed texts
    text_png(out, "tk_t_zoom.png", "zoom", GX - 4, ZH, 15)
    text_png(out, "tk_t_db.png", "dB", GX - 4, 24, 16, align="right")
    text_png(out, "tk_t_zoomy.png", "zoom", YZW + 8, RH, 11, align="centre")
    for i, t in enumerate(("level", "curve", "curve", "curve")):
        text_png(out, "tk_t_strip%d.png" % i, t, VW + 4, RH, 13, align="centre")
    # strip backgrounds with their scales
    for i in range(4):
        im = Image.new("RGBA", (VW, GH), (0x23, 0x23, 0x26, 0xff))
        d = ImageDraw.Draw(im)
        fn = font(12, bold=False)
        dim = (0x8a, 0x8a, 0x8e, 0xff)
        if i == 0:
            d.text((VW / 2 - d.textlength("100%", font=fn) / 2, 3), "100%", fill=dim, font=fn)
            d.text((VW / 2 - d.textlength("0%", font=fn) / 2, GH - 17), "0%", fill=dim, font=fn)
        else:
            d.line([(0, GH // 2), (VW, GH // 2)], fill=(0x5a, 0x5a, 0x5e, 0xff))
            for t, y in (("fast", 3), ("lin", GH // 2 + 2), ("slow", GH - 17)):
                d.text((VW / 2 - d.textlength(t, font=fn) / 2, y), t, fill=dim, font=fn)
        im.save(os.path.join(out, "tk_strip%d.png" % i))
    # zoom strips: white arrows and "zoom -" / "zoom +", the same on both strips
    grey = (0x23, 0x23, 0x26, 0xff); white = (0xff, 0xff, 0xff, 0xff); txt = TXT
    zx = Image.new("RGBA", (GW, ZH), grey)
    d = ImageDraw.Draw(zx)
    fn = font(15)
    d.polygon([(6, ZH // 2), (20, 5), (20, ZH - 6)], fill=white)
    d.text((26, 3), "zoom -", fill=txt, font=fn)
    d.polygon([(GW - 6, ZH // 2), (GW - 20, 5), (GW - 20, ZH - 6)], fill=white)
    tw = d.textlength("zoom +", font=fn) if fn else 50
    d.text((GW - 26 - tw, 3), "zoom +", fill=txt, font=fn)
    zx.save(os.path.join(out, "tk_zx.png"))
    zy = Image.new("RGBA", (YZW, GH), grey)
    d = ImageDraw.Draw(zy)
    fs = font(16)
    d.polygon([(YZW // 2, 5), (YZW - 7, 19), (7, 19)], fill=white)
    d.text((YZW // 2 - 4, 21), "+", fill=txt, font=fs)
    d.polygon([(YZW // 2, GH - 5), (YZW - 7, GH - 19), (7, GH - 19)], fill=white)
    d.text((YZW // 2 - 3, GH - 39), "-", fill=txt, font=fs)
    zy.save(os.path.join(out, "tk_zy.png"))
    # guide lines in the picture: centre, half and quarter of the waveform height (they match the dB labels)
    gl = Image.new("RGBA", (GW, GH), (0, 0, 0, 0))
    d = ImageDraw.Draw(gl)
    mid = GH // 2
    for frac, a in ((0.0, 0x50), (0.5, 0x38), (0.25, 0x28)):
        for sgn in ((1,) if frac == 0.0 else (1, -1)):
            y = int(round(mid - sgn * frac * (mid - 3)))
            d.line([(0, y), (GW, y)], fill=(0xff, 0xff, 0xff, a))
    gl.save(os.path.join(out, "tk_guides.png"))


# ---- the two pages -----------------------------------------------------------------------------------------------
def rect(x, y, w, h):
    return "%d %d %d %d" % (x, y, w, h)


def touch_pad(prm, pad, r):
    return xypad("touch %02d" % pad, "ResetOnGestureEnd/" + prm("T%02d X" % pad), "ResetOnGestureEnd/" + prm("T%02d Y" % pad),
                 "tk_none.png", r)


def db_labels(prm, first):
    """dB at the top edge, half and quarter height of the waveform (left of the picture), big enough to read"""
    mid = GH // 2
    ys = [GY + 2, int(round(GY + mid - 0.5 * (mid - 3))), int(round(GY + mid - 0.25 * (mid - 3)))]
    c = [label("db %d" % k, "Value", prm(first[k]), rect(0, ys[k] - 15 if k else ys[k] - 4, GX - 4, 30), 24.0, "ffc8c8cc")
         for k in range(3)]
    c.append(image("db unit", "0", rect(0, GY + GH - 28, GX - 4, 24), "tk_t_db.png"))
    return c


def picture(prm, wave_names, env_names, lines):
    """the picture, its zoom strips; lines = [(handle name, image)] marker lines over it"""
    c = [image("zoom strip", "0", rect(GX, ZY, GW, ZH), "tk_zx.png"),
         image("zoom label", "0", rect(0, ZY, GX - 4, ZH), "tk_t_zoom.png"),
         image("picture bg", BG, rect(GX, GY, GW, GH)),
         image("guides", "0", rect(GX, GY, GW, GH), "tk_guides.png"),
         image("height strip", "0", rect(YZX, GY, YZW, GH), "tk_zy.png"),
         image("height label", "0", rect(YZX - 4, ROW_Y, YZW + 8, RH), "tk_t_zoomy.png")]
    for k in range(COLS):
        c.append(strip("w%03d" % k, "tk_wave.png", 2 * WLEVELS, prm(wave_names % k), rect(GX + k * COLW, GY, COLW, GH)))
    for k in range(COLS):
        c.append(strip("e%03d" % k, "tk_env.png", EFRAMES, prm(env_names % k), rect(GX + k * COLW, GY, COLW, GH)))
    for i, (h, img) in enumerate(lines):   # 3 px line: a pad 3 px wider than the picture puts its left edge at value * width
        c.append(xypad("line %d" % i, prm(h), FIXED_MID, img, rect(GX - 1 - i % 2, GY, GW + 3, GH)))
    return c


def x_row(prm, handles, pad):
    """one row below the picture: handles = [(name, handle param, image)], in playing order; one touch surface"""
    c = [image("row bg", ROWBG, rect(GX - HW // 2, ROW_Y, GW + HW, RH))]
    for txt, h, img in handles:
        # the pad is one handle wider than the row, so the handle's centre sits on value * width
        c.append(xypad("handle %s" % txt, prm(h), FIXED_MID, img, rect(GX - HW // 2, ROW_Y, GW + HW, RH)))
    c.append(touch_pad(prm, pad, rect(GX, ROW_Y, GW, RH)))   # x 0..1 = the same scale as the handles
    return c


def page_common(prm, probe):
    return [label("inst", "Value", prm("Inst Name"), rect(GX, 2, 700, 38), 30.0, "ffffffff"),   # 0.23: number + sample name / empty
            label("probe", "Value", prm(probe), rect(1180, 6, 90, 30), 14.0, "00000000")]   # the MPC asks its text when the page opens


# ---- page BROWSE (0.20) -----------------------------------------------------------------------------------------------
BX, BW, BY, BRH, BROWS = 20, 880, 36, 36, 8   # list: x, width, top, line height, lines


def page_browse(prm):
    """after the MPC's browser: the folder and the selected file's info on top, 8 lines (Value labels: their texts come
    from the plugin) with a bar on the selected one, and on the right 8 places (favourites, recent folders, drives);
    a touch surface over each list"""
    PX = BX + BW + 16
    PW = 1260 - PX
    c = [image("list bg", "0", rect(BX, BY, BW, BRH * BROWS), "tk_brbg.png"),
         # the bar: puck centre = top + 17 + (1 - value) * 7 lines
         xypad("selection", FIXED_MID, prm("Brw Sel"), "tk_brsel.png", rect(BX, BY + BRH // 2 - 17, BW, BRH * (BROWS - 1) + 34)),
         image("up button", "0", rect(BX, 1, 104, 33), "tk_brup.png"),
         xypad("touch up", "ResetOnGestureEnd/" + prm("TU X"), "ResetOnGestureEnd/" + prm("TU Y"), "tk_none.png", rect(BX, 0, 110, 35)),
         label("folder", "Value", prm("Brw Path"), rect(BX + 116, 2, 440, 32), 22.0, "ffc8c8cc"),
         label("info", "Value", prm("Brw Info"), rect(BX + 566, 0, 1260 - BX - 566, 36), 28.0, "ffffd34a")]   # 0.23: bigger
    for k in range(BROWS):
        c.append(label("line %d" % (k + 1), "Value", prm("Row %d" % (k + 1)), rect(BX + 12, BY + BRH * k, BW - 16, BRH), 30.0, "ffffffff"))
    c.append(xypad("touch list", "ResetOnGestureEnd/" + prm("TL X"), "ResetOnGestureEnd/" + prm("TL Y"), "tk_none.png",
                   rect(BX, BY, BW, BRH * BROWS)))
    c.append(image("places bg", "0", rect(PX, BY, PW, BRH * BROWS), "tk_brplaces.png"))
    for k in range(BROWS):
        c.append(label("place %d" % (k + 1), "Value", prm("Place %d" % (k + 1)), rect(PX + 10, BY + BRH * k, PW - 14, BRH), 27.0, "ffffffff"))
    c.append(xypad("touch places", "ResetOnGestureEnd/" + prm("TP X"), "ResetOnGestureEnd/" + prm("TP Y"), "tk_none.png",
                   rect(PX, BY, PW, BRH * BROWS)))
    return c


# ---- page BROWSE 2 (0.24, after XO): the list on the left, the 16 pads on the right ------------------------------
GX2, GY2, GCW, GCH = 620, 36, 160, 72   # grid: left, top, cell width, cell height (4 x 4, pad 1 bottom left)
LW2 = GX2 - BX - 16                     # width of the list


def page_browse2(prm):
    c = [image("list bg", "0", rect(BX, BY, LW2, BRH * BROWS), "tk_brbg2.png"),
         xypad("selection", FIXED_MID, prm("Brw Sel"), "tk_brsel2.png", rect(BX, BY + BRH // 2 - 17, LW2, BRH * (BROWS - 1) + 34)),
         image("up button", "0", rect(BX, 1, 104, 33), "tk_brup.png"),
         xypad("touch up", "ResetOnGestureEnd/" + prm("TU X"), "ResetOnGestureEnd/" + prm("TU Y"), "tk_none.png", rect(BX, 0, 110, 35)),
         label("folder", "Value", prm("Brw Path"), rect(BX + 116, 2, 440, 32), 22.0, "ffc8c8cc"),
         label("info", "Value", prm("Brw Info"), rect(BX + 566, 0, 1260 - BX - 566, 36), 28.0, "ffffd34a")]
    for k in range(BROWS):
        c.append(label("line %d" % (k + 1), "Value", prm("Row %d" % (k + 1)), rect(BX + 10, BY + BRH * k, LW2 - 14, BRH), 28.0, "ffffffff"))
    c.append(xypad("touch list", "ResetOnGestureEnd/" + prm("TL X"), "ResetOnGestureEnd/" + prm("TL Y"), "tk_none.png",
                   rect(BX, BY, LW2, BRH * BROWS)))
    c.append(image("grid bg", "0", rect(GX2, GY2, GCW * 4, GCH * 4), "tk_grid.png"))
    # the Cur Inst highlight: puck centre = left + w/2 + x * 3 cells, top + h/2 + (1 - y) * 3 cells
    c.append(xypad("grid cur", prm("Grid X"), prm("Grid Y"), "tk_gridcur.png", rect(GX2, GY2, GCW * 4, GCH * 4)))
    for i in range(16):
        col, row_top = i % 4, 3 - i // 4
        c.append(label("pad %d" % (i + 1), "Value", prm("Pad Name %02d" % (i + 1)),
                       rect(GX2 + GCW * col + 8, GY2 + GCH * row_top + 18, GCW - 12, 36), 21.0, "ffffffff"))
    c.append(xypad("touch grid", "ResetOnGestureEnd/" + prm("TG X"), "ResetOnGestureEnd/" + prm("TG Y"), "tk_none.png",
                   rect(GX2, GY2, GCW * 4, GCH * 4)))
    return c


# ---- FX pages (0.31): type pictures, live cutoff, LFO scope with a moving dot, audio path --------------------------
ICW, ICH = 140, 21                      # small type pictures under the type knobs
FSHW, FSHH = 300, 150                   # filter shape picture
RULX, RULY, RULW, RULH = 343, 372, 918, 40
SCX, SCY, SCW, SCH = 663, 340, 598, 230 # LFO scope
ACC = (0xd3, 0x11, 0x45, 0xff)
LIVE = (0x4c, 0xe0, 0x6a, 0xff)
FILTER_TYPES = ["Off", "LP 12", "LP 24", "HP 12", "HP 24", "BP", "Notch", "Ladder", "Comb +", "Comb -", "Vowel", "Phaser"]
EQ_TYPES = ["Off", "Peak", "Lo Shelf", "Hi Shelf", "HP", "LP", "BP", "Notch"]
WAVES = ["Tri", "Sine", "Square", "Saw", "Exp", "Ramp", "Random"]


def _resp(kind, x, res=0.5):
    """rough magnitude (dB) of a response shape at x in -1..1 (0 = cutoff, log axis), for the pictures only"""
    import math
    r = 1 + 3 * res
    if kind in ("LP 12", "LP", "Ladder"):
        return -12 * max(0.0, x) * 2 + (r * 3 * math.exp(-(x * 6) ** 2) if kind != "LP" else 0)
    if kind == "LP 24":
        return -24 * max(0.0, x) * 2 + r * 3 * math.exp(-(x * 6) ** 2)
    if kind in ("HP 12", "HP"):
        return -12 * max(0.0, -x) * 2 + (r * 3 * math.exp(-(x * 6) ** 2) if kind != "HP" else 0)
    if kind == "HP 24":
        return -24 * max(0.0, -x) * 2 + r * 3 * math.exp(-(x * 6) ** 2)
    if kind == "BP":
        return -14 * abs(x) * 2
    if kind == "Notch":
        return -30 * math.exp(-(x * 8) ** 2)
    if kind == "Peak":
        return 9 * math.exp(-(x * 4) ** 2)
    if kind == "Lo Shelf":
        return 8 / (1 + math.exp(x * 10))
    if kind == "Hi Shelf":
        return 8 / (1 + math.exp(-x * 10))
    if kind == "Comb +":
        return 7 * (0.5 + 0.5 * math.cos((x + 1) * math.pi * 6)) - 6
    if kind == "Comb -":
        return 7 * (0.5 - 0.5 * math.cos((x + 1) * math.pi * 6)) - 6
    if kind == "Vowel":
        return max(-24.0, 6 * math.exp(-((x + 0.45) * 9) ** 2) + 4 * math.exp(-((x - 0.15) * 9) ** 2) + 2 * math.exp(-((x - 0.5) * 9) ** 2) - 14)
    if kind == "Phaser":
        return -18 * math.exp(-((x + 0.2) * 9) ** 2) - 18 * math.exp(-((x - 0.25) * 9) ** 2)
    return 0.0


def _curve(d, kind, x0, y0, w, h, col, width, top_db=12.0, bot_db=-30.0):
    pts = []
    for i in range(w):
        x = (i / (w - 1)) * 2 - 1
        db = 0.0 if kind == "Off" else _resp(kind, x)
        db = min(top_db, max(bot_db, db))
        pts.append((x0 + i, y0 + (top_db - db) / (top_db - bot_db) * (h - 1)))
    d.line(pts, fill=col, width=width)


def _wave_points(w, n, x0, y0, ww, hh):
    import math, random
    rnd = random.Random(7)
    vals = [rnd.uniform(-1, 1) for _ in range(8)]
    pts = []
    for i in range(n):
        p = i / (n - 1)
        if w == "Tri": v = 4 * p if p < 0.25 else (2 - 4 * p if p < 0.75 else 4 * p - 4)
        elif w == "Sine": v = math.sin(2 * math.pi * p)
        elif w == "Square": v = 1 if p < 0.5 else -1
        elif w == "Saw": v = 2 * p - 1
        elif w == "Exp": v = (math.exp(-4 * p) - math.exp(-4)) / (1 - math.exp(-4))
        elif w == "Ramp": v = p
        else: v = vals[min(7, int(p * 8))]
        pts.append((x0 + p * (ww - 1), y0 + (1 - (v + 1) / 2) * (hh - 1)))
    return pts


def make_fx_pngs(out):
    # small type pictures (one frame per type)
    for name, kinds in (("tk_ic_ftype.png", FILTER_TYPES), ("tk_ic_eq.png", EQ_TYPES)):
        im = Image.new("RGBA", (ICW, ICH * len(kinds)), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        for f, k in enumerate(kinds):
            if k != "Off":
                _curve(d, k, 2, f * ICH + 2, ICW - 4, ICH - 4, ACC, 2, 10.0, -26.0)
        im.save(os.path.join(out, name))
    im = Image.new("RGBA", (ICW, ICH * len(WAVES)), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for f, w in enumerate(WAVES):
        d.line(_wave_points(w, 140, 2, f * ICH + 2, ICW - 4, ICH - 4), fill=ACC, width=2)
    im.save(os.path.join(out, "tk_ic_wave.png"))
    # filter shape (FILTER page)
    im = Image.new("RGBA", (FSHW, FSHH * len(FILTER_TYPES)), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for f, k in enumerate(FILTER_TYPES):
        y0 = f * FSHH
        d.rectangle([0, y0, FSHW - 1, y0 + FSHH - 1], fill=(0x1a, 0x1a, 0x1c, 0xff), outline=(0x44, 0x44, 0x48, 0xff))
        d.line([(FSHW // 2, y0 + 4), (FSHW // 2, y0 + FSHH - 5)], fill=(0x44, 0x44, 0x48, 0xff), width=1)
        if k == "Off":
            d.text((12, y0 + 10), "no filter", fill=TXT, font=font(18, bold=False))
        else:
            _curve(d, k, 6, y0 + 10, FSHW - 12, FSHH - 20, ACC, 3)
            d.text((10, y0 + 6), k, fill=(0xff, 0xff, 0xff, 0xff), font=font(18))
    im.save(os.path.join(out, "tk_fshape.png"))
    # frequency ruler and the live cutoff mark
    im = Image.new("RGBA", (RULW, RULH), (0x1a, 0x1a, 0x1c, 0xff))
    d = ImageDraw.Draw(im)
    import math
    for f in (20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000):
        x = int(round(math.log(f / 20) / math.log(1000) * (RULW - 3))) + 1
        d.line([(x, 0), (x, 8)], fill=(0x88, 0x88, 0x8c, 0xff), width=1)
        t = ("%dk" % (f // 1000)) if f >= 1000 else str(f)
        tw = d.textlength(t, font=font(15, bold=False))
        d.text((min(RULW - tw - 2, max(2, x - tw / 2)), 12), t, fill=TXT, font=font(15, bold=False))
    im.save(os.path.join(out, "tk_ruler.png"))
    Image.new("RGBA", (3, RULH), (0xff, 0xd3, 0x4a, 0xff)).save(os.path.join(out, "tk_cutm.png"))
    # LFO scope: one cycle of the wave, frame = wave
    im = Image.new("RGBA", (SCW, SCH * len(WAVES)), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for f, w in enumerate(WAVES):
        y0 = f * SCH
        d.rectangle([0, y0, SCW - 1, y0 + SCH - 1], fill=(0x1a, 0x1a, 0x1c, 0xff), outline=(0x44, 0x44, 0x48, 0xff))
        d.line([(0, y0 + SCH // 2), (SCW - 1, y0 + SCH // 2)], fill=(0x33, 0x33, 0x38, 0xff), width=1)
        d.line(_wave_points(w, SCW, 8, y0 + 8, SCW - 16, SCH - 16), fill=ACC, width=3)
    im.save(os.path.join(out, "tk_scope.png"))
    dot = Image.new("RGBA", (16, 16), (0, 0, 0, 0))
    ImageDraw.Draw(dot).ellipse([1, 1, 14, 14], fill=LIVE, outline=(0xff, 0xff, 0xff, 0xff), width=2)
    dot.save(os.path.join(out, "tk_dot.png"))
    # audio path of an instrument
    im = Image.new("RGBA", (1238, 56), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    steps = ["Sample", "Drive", "Filter", "EQ", "LFO Level / Pan", "Mute / Solo / Pan", "Out / Bus"]
    x = 0
    fn = font(19)
    for i, st in enumerate(steps):
        w = int(d.textlength(st, font=fn)) + 24
        d.rounded_rectangle([x, 8, x + w, 48], radius=8, fill=(0x2a, 0x2a, 0x30, 0xff), outline=(0x66, 0x66, 0x6c, 0xff), width=2)
        d.text((x + 12, 16), st, fill=(0xff, 0xff, 0xff, 0xff), font=fn)
        x += w
        if i < len(steps) - 1:
            d.polygon([(x + 8, 22), (x + 22, 28), (x + 8, 34)], fill=ACC)
            d.line([(x + 2, 28), (x + 10, 28)], fill=ACC, width=3)
            x += 28
    im.save(os.path.join(out, "tk_path.png"))


def page_fx(prm, name):
    """additions to the FX pages (0.31)"""
    c = [label("inst", "Value", prm("Inst Name"), rect(GX, 0, 700, 33), 26.0, "ffffffff")]
    if name == "FILTER":
        c += [label("probe", "Value", prm("Probe F"), rect(1180, 2, 90, 30), 14.0, "00000000"),
              strip("ftype icon", "tk_ic_ftype.png", len(FILTER_TYPES), prm("Ic FType"), rect(133, 163, ICW, ICH)),
              strip("filter shape", "tk_fshape.png", len(FILTER_TYPES), prm("Ic FType"), rect(343, 196, FSHW, FSHH)),
              label("cut live", "Value", prm("Cut Live"), rect(670, 250, 590, 50), 34.0, "ff4ce06a"),
              image("ruler", "0", rect(RULX, RULY, RULW, RULH), "tk_ruler.png"),
              xypad("cut mark", prm("H Cut"), FIXED_MID, "tk_cutm.png", rect(RULX - 1, RULY, RULW + 3, RULH)),
              image("audio path", "0", rect(23, 470, 1238, 56), "tk_path.png")]
    elif name == "EQ":
        c.append(label("probe", "Value", prm("Probe Q"), rect(1180, 2, 90, 30), 14.0, "00000000"))
        for b, y in enumerate((163, 314, 465, 616)):
            c.append(strip("eq%d icon" % (b + 1), "tk_ic_eq.png", len(EQ_TYPES), prm("Ic EQ%d" % (b + 1)), rect(133, y, ICW, ICH)))
    else:
        l = int(name[-1])
        c += [label("probe", "Value", prm("Probe L%d" % l), rect(1180, 2, 90, 30), 14.0, "00000000"),
              strip("wave icon", "tk_ic_wave.png", len(WAVES), prm("Ic Wave%d" % l), rect(133, 314, ICW, ICH)),
              strip("scope", "tk_scope.png", len(WAVES), prm("Ic Wave%d" % l), rect(SCX, SCY, SCW, SCH)),
              xypad("dot", prm("H L%dX" % l), prm("H L%dY" % l), "tk_dot.png", rect(SCX + 8 - 8, SCY + 8 - 8, SCW - 16 + 16, SCH - 16 + 16)),
              label("lfo live", "Value", prm("L%d Live" % l), rect(23, 480, 630, 50), 32.0, "ff4ce06a")]
    return c


def page_wave(prm):
    c = page_common(prm, "Probe W")
    c += db_labels(prm, ["dB W Top", "dB W Half", "dB W Qtr"])
    # amber lines (ends of A, D, S, R) first, so the white Start / End lines are drawn over them
    c += picture(prm, "WC%03d", "EC%03d", [("H WAtt", "tk_marka.png"), ("H WDec", "tk_marka.png"), ("H WSus", "tk_marka.png"),
                                           ("H WRel", "tk_marka.png"), ("H WPlay", "tk_markp.png"), ("H Start", "tk_mark.png"),
                                           ("H End", "tk_mark.png")])
    c.append(touch_pad(prm, 13, rect(GX, GY, GW, GH)))   # slide sideways on the picture: move the view
    c += x_row(prm, [("S", "H Start", "tk_hs.png"), ("E", "H End", "tk_he.png")], 2)
    c.append(touch_pad(prm, 0, rect(GX, ZY, GW, ZH)))
    c.append(touch_pad(prm, 1, rect(YZX, GY, YZW, GH)))
    return c


def page_env(prm):
    c = page_common(prm, "Probe E")
    c += db_labels(prm, ["dB E Top", "dB E Half", "dB E Qtr"])
    c += picture(prm, "GW%03d", "GE%03d", [("H Attack", "tk_marka.png"), ("H Decay", "tk_marka.png"), ("H Sus", "tk_marka.png"),
                                           ("H Release", "tk_marka.png"), ("H EPlay", "tk_markp.png"), ("H EStart", "tk_mark.png"),
                                           ("H EEnd", "tk_mark.png")])
    c.append(touch_pad(prm, 14, rect(GX, GY, GW, GH)))
    c += x_row(prm, [("A", "H Attack", "tk_ha.png"), ("D", "H Decay", "tk_hd.png"), ("Sus", "H Sus", "tk_hsu.png"),
                     ("R", "H Release", "tk_hr.png")], 6)
    c.append(touch_pad(prm, 4, rect(GX, ZY, GW, ZH)))
    c.append(touch_pad(prm, 5, rect(YZX, GY, YZW, GH)))
    for i, (h, img) in enumerate((("Sus Level", "tk_vs.png"), ("A Curve", "tk_va.png"), ("D Curve", "tk_vd.png"),
                                  ("R Curve", "tk_vr.png"))):
        x = VX[i]
        c.append(image("strip bg %d" % i, "0", rect(x, GY, VW, GH), "tk_strip%d.png" % i))
        c.append(image("strip label %d" % i, "0", rect(x - 2, ROW_Y, VW + 4, RH), "tk_t_strip%d.png" % i))
        # puck pad VH taller than the strip, so the puck's centre sits on value * height (1 = top)
        c.append(xypad("strip handle %d" % i, FIXED_MID, prm(h), img, rect(x, GY - VH // 2, VW, GH + VH)))
        c.append(touch_pad(prm, 9 + i, rect(x, GY, VW, GH)))
    return c


# Q-Links (0.26): a page's knobs reach only that page's controls. Banks of four with nothing (pages with 8 or 4
# controls) repeat the filled banks, so the Q-Link button never lands on an empty bank.
BANKS_ROWTOPDOWN = [[13, 14, 15, 16], [9, 10, 11, 12], [5, 6, 7, 8], [1, 2, 3, 4]]


def fill_qlinks(path, tui, idx):
    q = load_pairs(path)
    for m in get(get(q, "Screen Mode Q-Links"), "map"):
        ql = get(m, "Q-Links")
        val = {k: v for k, v in ql}
        banks = [[val["Q-Link %d" % n] for n in bank] for bank in BANKS_ROWTOPDOWN]
        filled = [b for b in banks if any(v >= 0 for v in b)]
        if not filled or len(filled) == 4:
            continue
        k = 0
        for bi, bank in enumerate(BANKS_ROWTOPDOWN):
            if any(v >= 0 for v in banks[bi]):
                continue
            src = filled[k % len(filled)]; k += 1
            for n, v in zip(bank, src):
                val["Q-Link %d" % n] = v
        for i, (key, _v) in enumerate(ql):
            ql[i] = (key, val[key])
    with open(path, "w", encoding="utf-8") as f:
        f.write(dump(q) + "\n")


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
            if name in ("WAVE", "VOL ENV"):
                comps = get(get(t, "componentDefinition"), "componentsData")
                add = page_wave(prm) if name == "WAVE" else page_env(prm)
                comps.extend(P(add))
                done.append("%s +%d" % (name, len(add)))
        if len(done) != 2:
            sys.exit("ui.json needs pages named WAVE and VOL ENV")
        # KITS: the name of the selected kit, big, under the knobs (a Value label: its text comes from the plugin)
        for t in tabs:
            if get(t, "tabName") == "KITS":
                comps = get(get(t, "componentDefinition"), "componentsData")
                comps.append(P(label("kit name", "Value", prm("Kit Name"), rect(40, 372, 1200, 64), 44.0, "ffffffff")))
                done.append("KITS +1")
            if get(t, "tabName") == "BROWSE":
                comps = get(get(t, "componentDefinition"), "componentsData")
                for e in page_browse(prm):
                    comps.append(P(e))
                done.append("BROWSE +%d" % len(page_browse(prm)))
                # the Browse knob is a "knobBrowse": the data-wheel push toggles Brw Enter (open the folder / load the file)
                # 0.26: it is the only control of the page that takes the hardware focus, so the data wheel is on the list
                for e in comps:
                    cd = get(e, "componentData")
                    if get(cd, "name") == "Browse":
                        set_(cd, "type", "knobBrowse")
                    else:
                        try:
                            set_(get(e, "bounds"), "acceptsHWFocus", "No")
                        except KeyError:
                            pass
            if get(t, "tabName") == "BROWSE 2":
                comps = get(get(t, "componentDefinition"), "componentsData")
                for e in page_browse2(prm):
                    comps.append(P(e))
                done.append("BROWSE 2 +%d" % len(page_browse2(prm)))
                for e in comps:
                    cd = get(e, "componentData")
                    if get(cd, "name") == "Browse":
                        set_(cd, "type", "knobBrowse")
            if get(t, "tabName") in ("FILTER", "EQ", "LFO 1", "LFO 2", "LFO 3"):   # 0.30 / 0.31: pad name, pictures, live values
                comps = get(get(t, "componentDefinition"), "componentsData")
                add = page_fx(prm, get(t, "tabName"))
                comps.extend(P(add))
                done.append("%s +%d" % (get(t, "tabName"), len(add)))
            if get(t, "tabName") == "MIDI":
                comps = get(get(t, "componentDefinition"), "componentsData")
                comps.append(P(label("learn info", "Value", prm("Learn Info"), rect(40, 318, 1200, 44), 32.0, "ffffffff")))
                comps.append(P(image("cc table", "0", rect(40, 366, 1200, 250), "tk_cctable.png")))
                done.append("MIDI +2")
        # 0.28: action buttons are plain push buttons: an image Button (no switch look) whose handle is wrapped in
        # ResetOnGestureEnd (back to off when the finger lifts); the plugin acts on the press (see PushBtn in
        # MPCtakt.cpp). 0.29: red while the finger is down (gestureBehaviour Hold), grey again when it lifts.
        push_names = ("Load Kit", "Save Kit", "MIDI Learn", "Clear Learn", "Up", "Open", "Load", "Fav", "Clear")
        push = {prm(n): n for n in push_names}
        buttons = {}
        npush = 0
        for t in tabs:
            for e in get(get(t, "componentDefinition"), "componentsData"):
                try:
                    m = get(get(e, "handle remapping"), "map")
                    cd = get(e, "componentData")
                except KeyError:
                    continue
                for kv in m:
                    v = get(kv, "value")
                    if v in push and get(kv, "key") == "Data" and get(cd, "type") == "toggle":
                        set_(kv, "value", "ResetOnGestureEnd/" + v)
                        b = get(get(e, "bounds"), "bounds").split()
                        w, h = int(b[2]), int(b[3])
                        img = "tk_btn_%s.png" % push[v].lower().replace(" ", "_")
                        imgp = img.replace(".png", "_on.png")
                        buttons[img] = (push[v], min(w - 24, 190), min(h - 20, 58), False)
                        buttons[imgp] = (push[v], min(w - 24, 190), min(h - 20, 58), True)
                        set_(cd, "type", "Button")
                        set_(cd, "data", P({"version": 2, "onImage": imgp, "offImage": img, "buttonId": 1,
                                            "numButtonsInGroup": 1, "handleName": "Data", "gestureBehaviour": "Hold"}))
                        npush += 1
        done.append("push buttons %d" % npush)
        # knobBrowse = knobUni whose Enter (data-wheel push) toggles Brw Enter instead of opening the knob overlay
        defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
        if not any(get(d, "key") == "knobBrowse" for d in defs):
            uni = next(d for d in defs if get(d, "key") == "knobUni")
            kb = copy.deepcopy(uni)
            set_(kb, "key", "knobBrowse")
            for a in get(get(kb, "value"), "actions"):
                if get(a, "onAction") == "Enter Pressed":
                    set_(a, "handler", "Toggle Switch"); set_(a, "handleName", prm("Brw Enter")); set_(a, "additionalData", "")
            defs.append(kb)
        # Integer parameters stepped one by one on the knobs and the data wheel: the MPC ignores the plugin's integer
        # steps and turns a parameter in 1/100ths of its range, so Kit Prog 1..128 skipped values (0.18.2).
        # replacementStrings make it discrete; its strings replace the value text (so the kit name is shown by the
        # Kit Name label instead).
        reps = get(get(tui, "pageData"), "replacementStrings")
        for name, values in (("Kit Prog", ["%03d" % k for k in range(1, 129)]), ("Kit Bank", ["%03d" % k for k in range(128)]),
                             ("Browse", ["<  >"] * 128)):
            key = prm(name)
            if not any(get(e, "key") == key for e in reps):
                reps.append(P({"key": key, "value": values}))
        with open(tui_path, "w", encoding="utf-8") as f:
            f.write(dump(tui) + "\n")
        make_pngs(tmp)
        make_fx_pngs(tmp)
        for img, (text, w, h, on) in buttons.items():
            button_png(tmp, img, text.upper(), w, h, on)
        fill_qlinks(os.path.join(tmp, "Q-Links.json"), tui, idx)
        skins = os.path.join(project, "skins")
        if os.path.isdir(skins):
            shutil.rmtree(skins)
        shutil.copytree(tmp, skins)
        print("skins/ written: " + ", ".join(done))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
