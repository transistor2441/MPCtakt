#!/usr/bin/env python3
"""make_skin.py - builds MPCtakt's "skins/" folder: the SDK's generated UI (from ui.json) plus the WAVE and ENV pictures.

Why: the SDK's gen_ui.py makes the knob pages, but it cannot draw a waveform. This script runs gen_ui.py, then adds to
the tabs WAVE and AMP ENV (their two top knob rows are left empty in ui.json):
  * WAVE: the current instrument's file on a time axis (Pitch stretches / squeezes it; red = played region, grey =
    outside), its volume envelope (amber), the Start / End lines, the end of the sustain (amber line), handles S and E
    on one row below the picture;
  * AMP ENV: the sound as it is played (time axis, backwards with Reverse) and the whole envelope with its release,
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
VX = [1076, 1127, 1178, 1229]        # AMP ENV: y strips Sustain, A curve, D curve, R curve
VW = 46
HW = 34                              # x handle width (and height)
VH = 20                              # y handle height
WLEVELS, ELEVELS = 28, 24            # must match kWLevels / kELevels in src/MPCtakt.cpp
EFRAMES = 1 + ELEVELS * (ELEVELS + 1) // 2
EFH = 152                            # envelope frame height in the PNG (scaled on screen); 0.33: 152 (was 72) for thinner lines

BG = "ff141414"
ROWBG = "ff1a1a1a"
STRIPBG = "ff232326"
# 0.58: MPCtakt's colour is blue (TerraContour's is amber); the accent of the knobs, switches, selectors and pictures
ACCENT = (0x3a, 0x86, 0xf0, 0xff)
ACCENT_HEX = "ff3a86f0"
BRIGHT = ACCENT    # played region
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
    # 0.41: a Text label draws only while its handle is valid: "Data" remapped to Parameter 0 (every plugin has it)
    e = entry(name, "Label", {"version": 1, "textStyle": {"version": 1, "font": {"version": 1, "name": "Titillium Web",
                                                                                "style": "Regular", "height": float(height)},
                                                          "colour": colour, "justification": "left verticallyCentred",
                                                          "case": "Original"},
                                "type": "Text", "handleName": "Data", "text": text}, rect)
    set_(get(e, "handle remapping"), "map", [P({"key": "Data", "value": "Parameter 0"})])
    return e


def image(name, colour, rect, img="Invalid"):   # 0.37: "" can crash the MPC (SDK 1.2); "Invalid" = no picture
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
_FONTS = {}


def font(size, bold=True):
    """0.58: Titillium Web (the MPC's own label font, in the SDK's tools/fonts), a little larger than the old DejaVu sizes
    (it is narrower); DejaVu if it is missing"""
    key = (size, bold)
    if key in _FONTS:
        return _FONTS[key]
    try:
        _FONTS[key] = ImageFont.truetype(os.path.join("tools", "fonts", "TitilliumWeb-Bold.ttf" if bold else "TitilliumWeb-SemiBold.ttf"),
                                         int(round(size * 1.18)))
        return _FONTS[key]
    except Exception:
        pass
    for f in (("DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf"), "/usr/share/fonts/truetype/dejavu/" +
              ("DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf")):
        try:
            _FONTS[key] = ImageFont.truetype(f, size)
            return _FONTS[key]
        except Exception:
            pass
    try:
        return ImageFont.load_default(size=size)
    except Exception:
        return None


def ctext(d, box, text, fn, fill, align="centre"):
    """0.58: a text centred (vertically, and horizontally unless align says) in box = (x0, y0, x1, y1), by its ink"""
    bb = d.textbbox((0, 0), text, font=fn)
    x0, y0, x1, y1 = box
    y = y0 + ((y1 - y0) - (bb[3] - bb[1])) / 2 - bb[1]
    tw = bb[2] - bb[0]
    x = {"left": x0 - bb[0], "centre": x0 + ((x1 - x0) - tw) / 2 - bb[0], "right": x1 - tw - bb[0]}[align]
    d.text((x, y), text, fill=fill, font=fn)


def fit_font(d, text, size, width, bold=True, smallest=12):
    fn = font(size, bold)
    while d.textlength(text, font=fn) > width and size > smallest:
        size -= 1; fn = font(size, bold)
    return fn


SEG_OFF, SEG_EDGE, SEG_TXT, CAPTION = (0x2b, 0x2d, 0x31, 0xff), (0x4e, 0x52, 0x5a, 0xff), (0xc8, 0xc8, 0xcc, 0xff), (0x9a, 0x9a, 0xa2, 0xff)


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
    # 0.58: as TerraContour's PANIC key: dark grey, light edge, bold white text centred; blue while pressed
    fill = ACCENT if pressed else (0x3a, 0x3b, 0x40, 0xff)
    edge = (0xff, 0xff, 0xff, 0xff) if pressed else (0x8d, 0x90, 0x99, 0xff)
    d.rounded_rectangle([1, 1, w - 2, h - 2], radius=10 if h > 34 else 8, fill=fill, outline=edge, width=2)
    size = 21 if len(text) > 10 else 24 if len(text) > 7 else 27
    if h <= 34: size = min(size, 21)   # 0.56: ZOOM OFF, a flat key
    fn = fit_font(d, text, size, w - 16, smallest=13)   # 0.44: narrow keys: a smaller text rather than a cut one
    ctext(d, (0, 0, w, h), text, fn, (0xf4, 0xf4, 0xf4, 0xff))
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
            d.rectangle([0, y0 + ypos(hi), COLW - 1, y0 + ypos(lo)], fill=ENVC)   # 0.33: 1 px when flat
            f += 1
    env.save(os.path.join(out, "tk_env.png"))

    Image.new("RGBA", (3, GH), MARK).save(os.path.join(out, "tk_mark.png"))
    Image.new("RGBA", (3, GH), ENVC).save(os.path.join(out, "tk_marka.png"))   # end of the sustain
    Image.new("RGBA", (3, GH), (0x4c, 0xe0, 0x6a, 0xff)).save(os.path.join(out, "tk_markp.png"))   # playhead (0.26)
    Image.new("RGBA", (2, 2), (0, 0, 0, 0)).save(os.path.join(out, "tk_none.png"))
    Image.new("RGBA", (4, 4 * 127), (0, 0, 0, 0)).save(os.path.join(out, "tk_none_fs.png"))   # 0.46: an invisible knob filmstrip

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
    # MIDI page: the fixed CC tables (must match tableSync() / tableSyncDt() / fxCc() in src/MPCtakt.cpp); 0.32: 4 columns
    tab = [("Sample", 14, 19), ("Level", 7, 89), ("Pitch", 18, 16), ("Start", 16, 20), ("End", 17, 21),
           ("Attack", 20, 79), ("Decay", 21, 81), ("Sus Level", 22, 82), ("Sus Time", 23, 80), ("Release", 24, 83),
           ("Gain", 19, 23), ("Pan", 10, 90), ("Mute", 9, 94), ("Solo", 15, 84), ("Reverse", 28, 17),
           ("Mode", 29, 85), ("Choke", 30, 86), ("Mono", 31, 87), ("A Curve", 25, 88), ("D Curve", 26, 91),
           ("R Curve", 27, 92), ("F Type", 70, 76), ("Cutoff", 74, 74), ("Reso", 71, 75), ("Drive", 75, 57),
           ("EQ 1-4", "33-48", "33-48"), ("LFO 1", "102-109", "102-109"), ("LFO 2", "110-117", "110-117"),
           ("LFO 3", "49-56", "49-56"), ("Sync L1 L2", "118 119", "118 119")]
    YEL, CYA = (0xff, 0xd3, 0x4a, 0xff), (0x7f, 0xd4, 0xff, 0xff)
    im = Image.new("RGBA", (1200, 250), (0x23, 0x23, 0x26, 0xff))
    d = ImageDraw.Draw(im)
    d.text((16, 6), "CC Map:", fill=TXT, font=font(18))
    d.text((108, 6), "MPCtakt", fill=YEL, font=font(18))
    d.text((204, 6), "/ Digitakt", fill=CYA, font=font(18))
    d.text((310, 6), "  CC Target Channel: MIDI channel n = pad n;  Cur Pad: the pad shown by EDIT", fill=TXT, font=font(18, bold=False))
    for i, (nm, a, b) in enumerate(tab):
        col, row = i // 8, i % 8
        x, y = 12 + col * 298, 32 + row * 24
        d.text((x, y), nm, fill=(0xff, 0xff, 0xff, 0xff), font=font(18, bold=False))
        if isinstance(a, int):
            d.text((x + 118, y), "%d" % a, fill=YEL, font=font(18))
            d.text((x + 172, y), "%d" % b, fill=CYA, font=font(18))
        else:
            d.text((x + 118, y), a, fill=(0xff, 0xff, 0xff, 0xff), font=font(18))
    d.text((12, 228), "EQ: per band type, freq, width, gain.  LFO: speed, mult, fade, dest, wave, phase, mode, depth.  CC 0 / 32 = Bank Select.",
           fill=TXT, font=font(15, bold=False))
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
            label("probe", "Value", prm(probe), rect(1180, 6, 90, 30), 22.0, "00000000")]   # the MPC asks its text when the page opens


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
ICW, ICH = 140, 34                      # small type pictures (0.34: taller, each shape stretched to the frame)
FSHW, FSHH = 300, 150                   # filter shape picture
RULX, RULY, RULW, RULH = 190, 474, 900, 34
SCX, SCY, SCW, SCH = 663, 442, 598, 176 # LFO scope (0.46: under the third row: Polarity, Offset)
ACC = (0x3a, 0x86, 0xf0, 0xff)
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
    for name, kinds, ICW in (("tk_ic_ftype.png", FILTER_TYPES, 140), ("tk_ic_eq.png", EQ_TYPES, 140), ("tk_ic_eqw.png", EQ_TYPES, 300)):
        im = Image.new("RGBA", (ICW, ICH * len(kinds)), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        if ICW == 300:   # 0.35: the wide EQ shapes sit on a dark band, with the type written for Off
            for f, k in enumerate(kinds):
                d.rectangle([0, f * ICH, ICW - 1, f * ICH + ICH - 1], fill=(0x1a, 0x1a, 0x1c, 0xff))
                if k == "Off":
                    d.text((10, f * ICH + 7), "off", fill=TXT, font=font(16, bold=False))
        for f, k in enumerate(kinds):
            if k != "Off":   # 0.34: the shape fills the picture (not to scale: it shows what the type does)
                vals = [_resp(k, (i / (ICW - 5)) * 2 - 1) for i in range(ICW - 4)]
                lo_, hi_ = min(vals), max(vals)
                lo_ = max(lo_, hi_ - 36.0)
                span = max(hi_ - lo_, 1e-6)
                pts = [(2 + i, f * ICH + 3 + (hi_ - max(v, lo_)) / span * (ICH - 6)) for i, v in enumerate(vals)]
                d.line(pts, fill=ACC, width=2)
        im.save(os.path.join(out, name))
    ICW = 140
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
    # 0.32: curve columns (frame = (lo, hi) pair, line + dim fill below), guides, mixer pieces
    for tag, h, top_db, bot_db in (("f", FGH, 24.0, -36.0), ("e", EGH, 18.0, -18.0), ("x", XH, 0.0, -1.0)):
        im = Image.new("RGBA", (10, h * GFRAMES), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        ypos = lambda lv: int(round((h - 3) * (1.0 - lv / (GLEVELS - 1)))) + 1
        f = 1
        for hi in range(GLEVELS):
            for lo in range(hi + 1):
                y0 = f * h
                d.rectangle([0, y0 + ypos(lo), 9, y0 + h - 1], fill=(0x3a, 0x86, 0xf0, 0x40))
                d.rectangle([0, y0 + ypos(hi), 9, y0 + ypos(lo) + 1], fill=(0xff, 0x4a, 0x7a, 0xff))   # 0.33: 2 px when flat
                f += 1
        im.save(os.path.join(out, "tk_gcol_%s.png" % tag))
        if tag == "x":
            continue
        g = Image.new("RGBA", (GCW, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(g)
        for f in (100, 1000, 10000):
            x = int(round(math.log(f / 20) / math.log(1000) * (GCW - 1)))
            d.line([(x, 0), (x, h - 1)], fill=(0x33, 0x33, 0x38, 0xff), width=1)
        step = 12 if tag == "f" else 6
        db = bot_db
        while db <= top_db:
            y = int(round((h - 3) * (top_db - db) / (top_db - bot_db))) + 1
            d.line([(0, y), (GCW - 1, y)], fill=(0x55, 0x55, 0x5a, 0xff) if db == 0 else (0x2c, 0x2c, 0x30, 0xff), width=1)
            d.text((4, max(0, y - 16)), "%+d" % db if db else "0 dB", fill=(0x77, 0x77, 0x7c, 0xff), font=font(12, bold=False))
            db += step
        g.save(os.path.join(out, "tk_gguides_%s.png" % tag))
    MH = MX_METER_H
    im = Image.new("RGBA", (14, MH * METER_FRAMES), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    seg = MH / (METER_FRAMES - 1)
    for fr in range(METER_FRAMES):
        y0 = fr * MH
        d.rectangle([0, y0, 13, y0 + MH - 1], fill=(0x10, 0x10, 0x12, 0xff))
        for s_ in range(fr):
            db = -48 + 51 * (s_ + 0.5) / (METER_FRAMES - 2)
            col = (0x4c, 0xe0, 0x6a, 0xff) if db < -9 else ((0xff, 0xd3, 0x4a, 0xff) if db < 0 else (0xff, 0x3a, 0x3a, 0xff))
            yb = y0 + MH - 1 - int(s_ * seg)
            d.rectangle([1, yb - int(seg) + 2, 12, yb], fill=col)
    im.save(os.path.join(out, "tk_meter.png"))
    tr = Image.new("RGBA", (8, MH), (0, 0, 0, 0)); ImageDraw.Draw(tr).rounded_rectangle([2, 0, 5, MH - 1], radius=2, fill=(0x44, 0x44, 0x48, 0xff)); tr.save(os.path.join(out, "tk_ftrack.png"))
    cap = Image.new("RGBA", (44, 18), (0, 0, 0, 0)); dc = ImageDraw.Draw(cap)
    dc.rounded_rectangle([0, 0, 43, 17], radius=4, fill=(0xd8, 0xd8, 0xdc, 0xff)); dc.line([(4, 9), (39, 9)], fill=(0x3a, 0x86, 0xf0, 0xff), width=2)
    cap.save(os.path.join(out, "tk_fcap.png"))
    ht = Image.new("RGBA", (68, 22), (0, 0, 0, 0)); dh = ImageDraw.Draw(ht)
    dh.line([(0, 11), (67, 11)], fill=(0x44, 0x44, 0x48, 0xff), width=3); dh.line([(34, 5), (34, 17)], fill=(0x66, 0x66, 0x6c, 0xff), width=1)
    ht.save(os.path.join(out, "tk_htrack.png"))
    hc = Image.new("RGBA", (8, 22), (0, 0, 0, 0)); ImageDraw.Draw(hc).rounded_rectangle([0, 1, 7, 20], radius=2, fill=(0xff, 0xd3, 0x4a, 0xff)); hc.save(os.path.join(out, "tk_hcap.png"))
    for nm, txt, on_col in (("m", "MUTE", (0xff, 0xd3, 0x4a, 0xff)), ("s", "SOLO", (0x4c, 0xe0, 0x6a, 0xff))):
        for on in (False, True):
            b = Image.new("RGBA", (70, 48), (0, 0, 0, 0)); db_ = ImageDraw.Draw(b)   # 0.37: 48 px tall (SDK 1.2: touch size)
            db_.rounded_rectangle([0, 0, 69, 47], radius=7, fill=on_col if on else SEG_OFF, outline=on_col if on else SEG_EDGE, width=2)
            ctext(db_, (0, 0, 70, 48), txt, fit_font(db_, txt, 20, 62), (0x10, 0x10, 0x10, 0xff) if on else SEG_TXT)   # 0.58: centred
            b.save(os.path.join(out, "tk_mx_%s%s.png" % (nm, "_on" if on else "")))
            # 0.45: the MIXER's own, bigger
            b = Image.new("RGBA", (74, 48), (0, 0, 0, 0)); db_ = ImageDraw.Draw(b)   # 0.48: 48 px tall (was 60)
            db_.rounded_rectangle([0, 0, 73, 47], radius=8, fill=on_col if on else SEG_OFF, outline=on_col if on else SEG_EDGE, width=2)
            ctext(db_, (0, 0, 74, 48), txt, fit_font(db_, txt, 24, 66), (0x10, 0x10, 0x10, 0xff) if on else SEG_TXT)
            b.save(os.path.join(out, "tk_mxb_%s%s.png" % (nm, "_on" if on else "")))
    for on in (False, True):   # LFO Sync: a button that says its state
        b = Image.new("RGBA", (190, 58), (0, 0, 0, 0)); dbb = ImageDraw.Draw(b)
        dbb.rounded_rectangle([1, 1, 188, 56], radius=10, fill=ACCENT if on else SEG_OFF, outline=ACCENT if on else SEG_EDGE, width=2)
        t = "SYNC ON" if on else "SYNC OFF"
        ctext(dbb, (0, 0, 190, 58), t, font(24), (0xff, 0xff, 0xff, 0xff) if on else SEG_TXT)
        b.save(os.path.join(out, "tk_sync%s.png" % ("_on" if on else "")))
    # audio path of an instrument
    im = Image.new("RGBA", (1238, 56), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    steps = ["Sample", "Filter + Drive (Drv Pos)", "EQ", "LFO Level / Pan", "Mute / Solo / Pan", "Out / Bus"]
    x = 0
    fn = font(19)
    for i, st in enumerate(steps):
        w = int(d.textlength(st, font=fn)) + 24
        d.rounded_rectangle([x, 8, x + w, 48], radius=8, fill=SEG_OFF, outline=SEG_EDGE, width=2)
        ctext(d, (x, 8, x + w, 48), st, fn, (0xff, 0xff, 0xff, 0xff))   # 0.58: centred
        x += w
        if i < len(steps) - 1:
            d.polygon([(x + 8, 22), (x + 22, 28), (x + 8, 34)], fill=ACCENT)
            d.line([(x + 2, 28), (x + 10, 28)], fill=ACCENT, width=3)
            x += 28
    im.save(os.path.join(out, "tk_path.png"))


GCX, GCW, GCOLS = 190, 900, 90          # curves: left, width (= the ruler), columns of 10 px (0.32)
SPEC_BANDS, SPEC_LEVELS = 30, 16         # 0.54: spectrum behind the FILTER / EQ curves
SEL_X, SEL_W, SEL_H = 760, 128, 34       # 0.54: LFO 1 / 2 / 3 and A / B selectors in the page's top line
# 0.57: all selectors 160 x 44 (they were missed): LFO's in the top line; MASTER FX's and SIDECHAIN's stacked at the right
# of the picture
SEL_W, SEL_H = 160, 44
SEL_RX, SEL_RY, SEL_RDY = 1100, 38, 50
LFO_SEL_X = 648
GLEVELS = 24
GFRAMES = 1 + GLEVELS * (GLEVELS + 1) // 2
METER_FRAMES = 32
FGY, FGH = 38, 150                      # FILTER curve: top, height; ruler below (0.34: above the knobs)
EGY, EGH = 38, 170                      # EQ curve


def curve(prm, fmt, top, h, tag):
    c = [image("curve bg", "ff1a1a1c", rect(GCX, top, GCW, h))]
    # 0.54: the spectrum of Cur Pad behind the curve: 30 bands of 1/3 octave (30 px each) on the same ruler
    for b in range(SPEC_BANDS):   # 0.58: before the stage (grey outline) under after it (blue bars)
        c.append(strip("specp %02d" % b, "tk_specp_%s.png" % tag, SPEC_LEVELS + 1, prm("Spec Pre %02d" % b), rect(GCX + b * 30, top, 30, h)))
    for b in range(SPEC_BANDS):
        c.append(strip("spec %02d" % b, "tk_spec_%s.png" % tag, SPEC_LEVELS + 1, prm("Spec %02d" % b), rect(GCX + b * 30, top, 30, h)))
    c.append(image("curve guides", "0", rect(GCX, top, GCW, h), "tk_gguides_%s.png" % tag))
    for k in range(GCOLS):
        c.append(strip("c%02d" % k, "tk_gcol_%s.png" % tag, GFRAMES, prm(fmt % k), rect(GCX + k * 10, top, 10, h)))
    return c


def page_fx(prm, name):
    """additions to the FX pages (0.31, 0.32)"""
    c = [label("inst", "Value", prm("Inst Name"), rect(GX, 0, 620 if name in ("FILTER", "EQ") else 700, 33), 26.0, "ffffffff")]
    if name in ("FILTER", "EQ"):   # 0.58: what the two spectra are
        c.append(image("spec legend", "0", rect(985, 1, 190, 32), "tk_speclegend_%s.png" % ("f" if name == "FILTER" else "e")))
    if name == "FILTER":
        c.append(label("probe", "Value", prm("Probe F"), rect(1180, 2, 90, 30), 22.0, "00000000"))
        c += curve(prm, "FC%02d", FGY, FGH, "f")
        c += [image("ruler", "0", rect(GCX, FGY + FGH + 2, GCW, RULH), "tk_ruler.png"),
              xypad("cut mark", prm("H Cut"), FIXED_MID, "tk_cutm.png", rect(GCX - 1, FGY + FGH + 2, GCW + 3, RULH)),
              label("cut live", "Value", prm("Cut Live"), rect(730, 0, 250, 33), 24.0, "ff4ce06a"),
              image("audio path", "0", rect(23, 548, 1238, 56), "tk_path.png")]
    elif name == "EQ":
        c.append(label("probe", "Value", prm("Probe Q"), rect(1180, 2, 90, 30), 22.0, "00000000"))
        c += curve(prm, "QC%02d", EGY, EGH, "e")
        c.append(image("ruler", "0", rect(GCX, EGY + EGH + 2, GCW, RULH), "tk_ruler.png"))
    else:
        l = "V" if name == "LFO" else int(name[-1])   # 0.54: one LFO page, LFO 1 / 2 / 3 chosen by LFO Sel
        if name == "LFO":
            for i in range(3):
                c.append(entry("lfo sel %d" % (i + 1), "Button", {"version": 2, "onImage": "tk_sel_l%d_on.png" % (i + 1), "offImage": "tk_sel_l%d.png" % (i + 1),
                                                                  "buttonId": i, "numButtonsInGroup": 3, "handleName": prm("LFO Sel"), "gestureBehaviour": "Instant"},
                               rect(LFO_SEL_X + i * (SEL_W + 8), 0, SEL_W, SEL_H)))
            set_(get(c[0], "bounds"), "bounds", rect(GX, 0, LFO_SEL_X - GX - 8, 33))   # the pad's name stops before them
        c += [label("probe", "Value", prm("Probe L%s" % l), rect(1180, 2, 90, 30), 22.0, "00000000"),
              strip("scope", "tk_scope.png", len(WAVES), prm("Ic Wave%s" % l), rect(SCX, SCY, SCW, SCH)),
              xypad("dot", prm("H L%sX" % l), prm("H L%sY" % l), "tk_dot.png", rect(SCX, SCY, SCW, SCH)),
              label("lfo live", "Value", prm("L%s Live" % l), rect(23, 480, 630, 50), 32.0, "ff4ce06a")]
    return c


# ---- MIXER (0.32, 0.33): 16 strips -------------------------------------------------------------------------------
MXW = 80
MX_METER_Y, MX_METER_H = 66, 196   # 0.45: the whole height (0..628), bigger texts; 0.48: the pad number on top


def tiny_knob(name, kind, handle, r):
    e = entry(name, kind, {"version": 1, "handleName": "Data"}, r)
    set_(get(e, "handle remapping"), "map", [P({"key": "Data", "value": handle})])
    set_(get(e, "bounds"), "acceptsHWFocus", "Yes")
    return e


def fader(name, handle, r):
    e = entry(name, "Slider", {"version": 3, "sliderType": "TrackAndThumb", "direction": "Vertical", "thumbImage": "tk_fcap.png",
                               "thumbTrackVisible": False, "revealedImage": "", "handleName": handle}, r)
    set_(get(e, "bounds"), "acceptsHWFocus", "Yes")
    return e


def page_mixer(prm):
    c = [label("probe", "Value", prm("Probe M"), rect(1180, 2, 90, 30), 22.0, "00000000")]
    for k in range(16):
        x, n = k * MXW, "%02d" % (k + 1)
        num = text_label("pad no %d" % k, str(k + 1), rect(x + 2, 0, MXW - 4, 32), 28.0, "ff3a86f0")   # 0.48: the pad number
        set_(get(get(get(num, "componentData"), "data"), "textStyle"), "justification", "horizontallyCentred verticallyCentred")
        set_(get(get(get(get(num, "componentData"), "data"), "textStyle"), "font"), "style", "Bold")
        c += [image("strip bg %d" % k, "ff1a1a1c" if k % 2 == 0 else "ff202024", rect(x + 1, 0, MXW - 2, 628)), num,
              label("name %d" % k, "Value", prm("Mix Name " + n), rect(x + 2, 32, MXW - 4, 30), 20.0, "ffffffff"),
              strip("meter %d" % k, "tk_meter.png", METER_FRAMES, prm("Meter " + n), rect(x + 8, MX_METER_Y, 14, MX_METER_H)),
              image("fader track %d" % k, "0", rect(x + 44, MX_METER_Y, 8, MX_METER_H), "tk_ftrack.png"),
              # 0.54: a slider, not a touch surface: it takes the focus like the other controls, so the data wheel moves it
              fader("fader %d" % k, prm("Level " + n), rect(x + 24, MX_METER_Y - 9, 48, MX_METER_H + 18)),
              label("level %d" % k, "Value", prm("Level " + n), rect(x + 2, 270, MXW - 4, 28), 24.0, "ffdedede"),
              tiny_knob("pan %d" % k, "knobMixBi", prm("Pan " + n), rect(x + 2, 300, 76, 78)),
              tiny_knob("gain %d" % k, "knobMixBi", prm("Gain " + n), rect(x + 2, 378, 76, 78)),
              entry("mute %d" % k, "Button", {"version": 2, "onImage": "tk_mxb_m_on.png", "offImage": "tk_mxb_m.png", "buttonId": 1,
                                             "numButtonsInGroup": 1, "handleName": prm("Mute " + n), "gestureBehaviour": "Instant"},
                    rect(x + 3, 462, 74, 48)),
              entry("solo %d" % k, "Button", {"version": 2, "onImage": "tk_mxb_s_on.png", "offImage": "tk_mxb_s.png", "buttonId": 1,
                                             "numButtonsInGroup": 1, "handleName": prm("Solo " + n), "gestureBehaviour": "Instant"},
                    rect(x + 3, 512, 74, 48)),
              tiny_knob("out %d" % k, "textMenuBig", prm("Out " + n), rect(x + 2, 564, 76, 48))]
    return c


def mixer_defs(defs):
    """0.45: the MIXER's knobs with bigger values: pan / gain (value 22 px under the knob), output (24 px)"""
    have = {get(d, "key") for d in defs}
    if "knobMixBi" not in have:
        kb = copy.deepcopy(next(d for d in defs if get(d, "key") == "knobTinyBi")); set_(kb, "key", "knobMixBi")
        for e in get(get(kb, "value"), "componentsData"):
            cd = get(e, "componentData")
            if get(cd, "name") == "focus": set_(get(e, "bounds"), "bounds", "0 0 76 78")
            if get(cd, "name") == "knob": set_(get(e, "bounds"), "bounds", "13 0 50 50")
            if get(cd, "name") == "value":
                set_(get(e, "bounds"), "bounds", "0 50 76 28")
                set_(get(get(get(cd, "data"), "textStyle"), "font"), "height", 24.0)
        defs.append(kb)
    if "textMenuBig" not in have:
        tm = copy.deepcopy(next(d for d in defs if get(d, "key") == "textMenu")); set_(tm, "key", "textMenuBig")
        for e in get(get(tm, "value"), "componentsData"):
            cd = get(e, "componentData")
            set_(get(e, "bounds"), "bounds", "0 0 76 48")
            if get(cd, "name") == "value":
                f = get(get(get(cd, "data"), "textStyle"), "font"); set_(f, "height", 24.0); set_(f, "style", "SemiBold")
        defs.append(tm)


def zoom_off(prm):
    """0.56: ZOOM OFF, a push button in the top right corner of the pages with a zoom. Written as a finished button (not
    a toggle converted later) because STRETCH gets its picture after that step; last on its page, so nothing covers it"""
    return {"version": 2, "componentData": {"version": 1, "name": "Zoom Off", "type": "Button",
                                            "data": {"version": 2, "onImage": "tk_btn_zoom_off_on.png", "offImage": "tk_btn_zoom_off.png",
                                                     "buttonId": 1, "numButtonsInGroup": 1, "handleName": "Data", "gestureBehaviour": "Hold"}},
            "handle remapping": {"version": 1, "map": [{"key": "Data", "value": "ResetOnGestureEnd/" + prm("Zoom Off")}]},
            "bounds": {"version": 1, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Hide", "whenVisible": "Always",
                       "boundsType": "Absolute", "bounds": rect(1130, 0, 146, 38)}}


def page_wave(prm):
    c = page_common(prm, "Probe W")
    c += db_labels(prm, ["dB W Top", "dB W Half", "dB W Qtr"])
    # amber lines (ends of A, D, S, R) first, so the white Start / End lines are drawn over them
    c += picture(prm, "WC%03d", "EC%03d", [("H WAtt", "tk_marka.png"), ("H WDec", "tk_marka.png"), ("H WSus", "tk_marka.png"),
                                           ("H WRel", "tk_marka.png"), ("H WPlay", "tk_markp.png"), ("H Start", "tk_mark.png"),
                                           ("H End", "tk_mark.png")])
    c += ruler_in(prm)   # 0.57.2
    c.append(touch_pad(prm, 13, rect(GX, GY, GW, GH)))   # slide sideways on the picture: move the view
    c += x_row(prm, [("S", "H Start", "tk_hs.png"), ("E", "H End", "tk_he.png")], 2)
    c.append(touch_pad(prm, 0, rect(GX, ZY, GW, ZH)))
    c.append(touch_pad(prm, 1, rect(YZX, GY, YZW, GH)))
    c.append(zoom_off(prm))
    return c


def ruler_in(prm):
    """0.57.2: the time axis inside the bottom of the WAVE / AMP ENV picture: a dark band, 9 ticks and 9 times (the same
    Ruler T texts as STRETCH's, for the page shown). Put before the picture's touch surface, so it takes no touch."""
    c = [image("ruler band", "0", rect(GX, GY + GH - 30, GW, 30), "tk_rband.png"),
         image("ruler ticks", "0", rect(GX, GY + GH - 8, GW, 8), "tk_rticks.png")]
    for i in range(9):
        x = GX + GW * i // 8
        w = 104
        x0 = min(max(x - w // 2, GX), GX + GW - w)
        c.append(label("ruler %d" % i, "Value", prm("Ruler T%d" % i), rect(x0, GY + GH - 31, w, 24), 18.0, "ffbdbdbd"))
    return c


def page_stretch(prm):
    """0.38: STRETCH: the WAVE picture (same view, same touch surfaces) and 9 ruler texts under it"""
    c = [label("inst", "Value", prm("Inst Name"), rect(GX, 2, 560, 38), 30.0, "ffffffff"),
         label("probe", "Value", prm("Probe S"), rect(1180, 6, 90, 30), 22.0, "00000000")]
    c += picture(prm, "WC%03d", "EC%03d", [("H WPlay", "tk_markp.png"), ("H Start", "tk_mark.png"), ("H End", "tk_mark.png")])
    c.append(label("ts info", "Value", prm("TS Info"), rect(GX + 6, GY + 2, GW - 12, 28), 22.0, "ff4ce06a"))
    c.append(label("ts region", "Value", prm("TS Region"), rect(GX + 6, GY + 30, GW - 12, 28), 22.0, "ffffffff"))
    c.append(touch_pad(prm, 13, rect(GX, GY, GW, GH)))
    c.append(touch_pad(prm, 0, rect(GX, ZY, GW, ZH)))
    c.append(touch_pad(prm, 1, rect(YZX, GY, YZW, GH)))
    c.append(image("ruler ticks", "0", rect(GX, ROW_Y, GW, 8), "tk_rticks.png"))
    for i in range(9):
        x = GX + GW * i // 8
        w = 112
        x0 = min(max(x - w // 2, 0), 1280 - w)
        c.append(label("ruler %d" % i, "Value", prm("Ruler T%d" % i), rect(x0, ROW_Y + 6, w, 28), 22.0, "ffbdbdbd"))
    c.append(zoom_off(prm))
    return c


def make_038_pngs(out):
    """0.38: ruler ticks (STRETCH), LFO ring (a dot on the knob's arc, under the knob), order of the effects (FX page)"""
    import math
    im = Image.new("RGBA", (GW, 8), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    for i in range(9):
        x = min(GW - 2, int(round(GW * i / 8)))
        d.rectangle([x, 0, x + 1, 7], fill=(0x9a, 0x9a, 0xa0, 0xff))
    im.save(os.path.join(out, "tk_rticks.png"))
    Image.new("RGBA", (GW, 30), (0x10, 0x10, 0x12, 0xb4)).save(os.path.join(out, "tk_rband.png"))   # 0.57.2: under the times
    # ring: 104 x 104 around a 90 px knob (7 px margin); frame 0 empty, 1..63 = value 0..1 over the 270 degree sweep
    S, N = 104, 64
    big = Image.new("RGBA", (S * 4, S * 4 * N), (0, 0, 0, 0)); d = ImageDraw.Draw(big)
    for f in range(1, N):
        t = (f - 1) / (N - 2)
        a = math.radians(-135 + 270 * t)
        cx = cy = S * 2
        r = (45 + 3.5) * 4
        x, y = cx + math.sin(a) * r, f * S * 4 + cy - math.cos(a) * r
        d.ellipse([x - 4.5 * 4, y - 4.5 * 4, x + 4.5 * 4, y + 4.5 * 4], fill=(0x4c, 0xe0, 0xff, 0xff))
    big.resize((S, S * N), Image.LANCZOS).save(os.path.join(out, "tk_ring.png"))
    # chain: boxes and arrows
    W, H = 1200, 150
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    ft = font(18); fs = font(15, bold=False)
    def box(x, y, w, h, t, sub=None, hl=False):
        d.rounded_rectangle([x, y, x + w, y + h], radius=8, fill=(0x14, 0x2a, 0x4a, 0xff) if hl else SEG_OFF,
                            outline=ACCENT if hl else SEG_EDGE, width=2)
        if sub:   # 0.58: texts centred in their box
            ctext(d, (x, y + 2, x + w, y + h * 0.55), t, ft, (0xee, 0xee, 0xee, 0xff)); ctext(d, (x, y + h * 0.5, x + w, y + h - 2), sub, fs, (0xbd, 0xbd, 0xbd, 0xff))
        else:
            ctext(d, (x, y, x + w, y + h), t, ft, (0xee, 0xee, 0xee, 0xff))
    def arrow(x0, y0, x1, y1):
        d.line([(x0, y0), (x1, y1)], fill=(0x9a, 0x9a, 0xa0, 0xff), width=2)
        import math as m
        a = m.atan2(y1 - y0, x1 - x0)
        p = [(x1, y1), (x1 - 9 * m.cos(a) + 5 * m.sin(a), y1 - 9 * m.sin(a) - 5 * m.cos(a)), (x1 - 9 * m.cos(a) - 5 * m.sin(a), y1 - 9 * m.sin(a) + 5 * m.cos(a))]
        d.polygon(p, fill=(0x9a, 0x9a, 0xa0, 0xff))
    # 0.39: clearer: the pad chain on top, one send bus under it, the effects, one return bus to Out
    G = (0x9a, 0x9a, 0xa0, 0xff)
    y1, h1 = 8, 48
    steps = [("Sample", "pitch, env"), ("SRR / Bits", None), ("Filter", "drive pre/post"), ("EQ", "4 bands"), ("LFO", "level, pan"),
             ("Fader", "mute, solo, pan"), ("Duck", "sidechain"), ("Out", "Main / Bus")]
    bw, gap = 128, 18
    for i, (t, sub) in enumerate(steps):
        x = 4 + i * (bw + gap)
        box(x, y1, bw, h1, t, sub, hl=(t == "Out"))
        if i: arrow(x - gap + 1, y1 + h1 / 2, x - 2, y1 + h1 / 2)
    xd = 4 + 6 * (bw + gap) + bw // 2          # under Duck: the send bus
    xo = 4 + 7 * (bw + gap) + bw // 2          # under Out: the return bus
    yb, y2, h2, yr = 70, 86, 44, 142
    fx = [("Send 1-4", "to MPCtakt Out", 40, 180), ("Delay", "Dly Out", 300, 130), ("Reverb", "Rev Out", 520, 180), ("Chorus", "Cho Out", 790, 130)]
    d.line([(xd, y1 + h1), (xd, yb)], fill=G, width=2)
    d.line([(fx[0][2] + fx[0][3] // 2, yb), (xd, yb)], fill=G, width=2)
    d.text((xd + 8, yb + 2), "sends (post-fader)", fill=(0xbd, 0xbd, 0xbd, 0xff), font=fs)
    for t, sub, x, w in fx:
        cx = x + w // 2
        arrow(cx, yb, cx, y2 - 2)
        box(x, y2, w, h2, t, sub)
        if t != "Send 1-4":
            d.line([(cx, y2 + h2), (cx, yr)], fill=G, width=2)
    d.line([(fx[1][2] + fx[1][3] // 2, yr), (xo, yr)], fill=G, width=2)
    arrow(xo, yr, xo, y1 + h1 + 2)
    d.text((xo - 118, yr - 20), "returns", fill=(0xbd, 0xbd, 0xbd, 0xff), font=fs)
    ym = y2 + h2 // 2 + 4
    arrow(430 + 2, ym, 520 - 2, ym); d.text((440, ym - 20), "Dly>Rev", fill=(0xbd, 0xbd, 0xbd, 0xff), font=fs)
    arrow(790 - 2, ym, 700 + 2, ym); d.text((712, ym - 20), "Cho>Rev", fill=(0xbd, 0xbd, 0xbd, 0xff), font=fs)
    im.save(os.path.join(out, "tk_chain.png"))
    # 0.39: sidechain play head (a thin line, centred in an xypad as wide as the picture) and trigger lamp (off, on)
    hd = Image.new("RGBA", (3, XH), (0, 0, 0, 0)); ImageDraw.Draw(hd).rectangle([1, 0, 1, XH - 1], fill=(0xff, 0xff, 0xff, 0xe0))
    hd.save(os.path.join(out, "tk_schead.png"))
    lp = Image.new("RGBA", (40, 80), (0, 0, 0, 0)); dl = ImageDraw.Draw(lp)   # 0.57: 40 x 40 under the A / B selectors
    dl.ellipse([5, 5, 34, 34], fill=(0x2a, 0x2a, 0x2e, 0xff), outline=(0x6a, 0x6a, 0x70, 0xff), width=2)
    dl.ellipse([1, 41, 38, 78], fill=(0x5a, 0x10, 0x20, 0xff)); dl.ellipse([5, 45, 34, 74], fill=(0xff, 0x3a, 0x5a, 0xff), outline=(0xff, 0xc0, 0xc8, 0xff), width=2)
    lp.save(os.path.join(out, "tk_lamp.png"))


RING_NAMES = ["Pitch", "Level", "Pan", "Start", "Start Pos", "Cutoff", "Reso", "Drive", "EQ1 Gain", "EQ2 Gain", "EQ3 Gain",
              "EQ4 Gain", "EQ1 Freq", "EQ2 Freq", "EQ3 Freq", "EQ4 Freq", "SRR", "Bits", "Dly Send", "Rev Send", "Cho Send",
              "L1 Speed", "L2 Speed", "L3 Speed", "L1 Depth", "L2 Depth", "L3 Depth", "Dly Fdbk", "Rev Size", "Cho Depth",
              "LFO Speed", "LFO Depth"]   # = kRingNames (0.54: + the LFO page's views; 0.55.1: none on MASTER FX)


def add_rings(tui, tabs, prm, done):
    """0.38: under each knob whose value an LFO can move, a dot that shows the modulated value (Ring <name>)"""
    defs = {get(d, "key"): get(d, "value") for d in get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")}
    ring_of = {}
    for name in RING_NAMES:
        try:
            ring_of[prm(name)] = prm("Ring " + name)
        except KeyError:
            pass
    n = 0
    for t in tabs:
        comps = get(get(t, "componentDefinition"), "componentsData")
        out = []
        for e in comps:
            cd = get(e, "componentData"); typ = get(cd, "type")
            try:
                mp = get(get(e, "handle remapping"), "map")
                vals = [get(m, "value") for m in mp]
                handle = next((v for v in vals if v in ring_of), None)
            except KeyError:
                handle = None
            if handle and typ in defs:
                kb = next((get(get(x, "bounds"), "bounds") for x in get(defs[typ], "componentsData") if get(get(x, "componentData"), "type") == "Knob"), None)
                if kb:
                    bx, by, bw_, bh = map(int, get(get(e, "bounds"), "bounds").split())
                    kx, ky, kw, kh = map(int, kb.split())
                    m = max(4, round(kw * 7 / 90))
                    out.append(P(strip("ring %d" % n, "tk_ring.png", 64, ring_of[handle], rect(bx + kx - m, by + ky - m, kw + 2 * m, kh + 2 * m))))
                    n += 1
            out.append(e)
        comps[:] = out
    done.append("%d LFO rings" % n)


def page_env(prm):
    c = page_common(prm, "Probe E")
    c += db_labels(prm, ["dB E Top", "dB E Half", "dB E Qtr"])
    c += picture(prm, "GW%03d", "GE%03d", [("H Attack", "tk_marka.png"), ("H Decay", "tk_marka.png"), ("H Sus", "tk_marka.png"),
                                           ("H Release", "tk_marka.png"), ("H EPlay", "tk_markp.png"), ("H EStart", "tk_mark.png"),
                                           ("H EEnd", "tk_mark.png")])
    c += ruler_in(prm)   # 0.57.2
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
    c.append(zoom_off(prm))
    return c


# Q-Links (0.26; 0.55): a page's knobs reach only that page's controls. 0.55: the banks that have controls come first
# (bank 1 = the page's first row of knobs, as its first Q-Link rectangle), the others stay empty. Until 0.54 the
# controls kept the banks of their screen rows and the empty banks repeated the filled ones: a knob touched on WAVE (rows
# 3 and 4 of the grid) lit bank 3 or 4, and bank 4 of FX showed the knobs of its first row.
BANKS_ROWTOPDOWN = [[13, 14, 15, 16], [9, 10, 11, 12], [5, 6, 7, 8], [1, 2, 3, 4]]


def fill_qlinks(path, tui, idx):
    q = load_pairs(path)
    for m in get(get(q, "Screen Mode Q-Links"), "map"):
        if get(m, "Bank Direction") != "RowTopDown":
            continue
        ql = get(m, "Q-Links")
        val = {k: v for k, v in ql}
        banks = [[val["Q-Link %d" % n] for n in bank] for bank in BANKS_ROWTOPDOWN]
        filled = [b for b in banks if any(v >= 0 for v in b)]
        if not filled or len(filled) == 4:
            continue
        for bi, bank in enumerate(BANKS_ROWTOPDOWN):
            src = filled[bi] if bi < len(filled) else [-1, -1, -1, -1]
            for n, v in zip(bank, src):
                val["Q-Link %d" % n] = v
        for i, (key, _v) in enumerate(ql):
            ql[i] = (key, val[key])
    with open(path, "w", encoding="utf-8") as f:
        f.write(dump(q) + "\n")


# ---- 0.32: layout changes made after gen_ui ------------------------------------------------------------------------
EQ_IY, EQ_KY, EQ_KH, MEDIUM_W = 246, 286, 82, 300   # 0.35 EQ: band shape top, first knob top, knob row, width
MEDIUM = {"Focus": "0 0 300 78", "Knob": "4 7 64 64", "Name": "76 4 222 34", "Value": "76 40 222 36"}
SMALL = {"Focus": "0 0 172 66", "Knob": "4 4 58 58", "Name": "68 2 102 28", "Value": "68 32 102 32"}


def make_small_knobs(out):
    for src in ("knob_uni.png", "knob_bi.png"):
        im = Image.open(os.path.join(out, src))
        n = im.height // im.width
        w = im.width
        sm = Image.new("RGBA", (58, 58 * n), (0, 0, 0, 0))
        for f in range(n):
            sm.paste(im.crop((0, f * w, w, (f + 1) * w)).resize((58, 58), Image.LANCZOS), (0, f * 58))
        sm.save(os.path.join(out, src.replace(".png", "_s.png")))


def post032(tui, tabs, prm, done):
    defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
    # small knobs: copies of the kit's knobs at 172 x 66
    for key in ("knobUni", "knobBi", "knobUniMenu"):
        if any(get(d, "key") == key + "S" for d in defs):
            continue
        d = copy.deepcopy(next(x for x in defs if get(x, "key") == key))
        set_(d, "key", key + "S")
        for e in get(get(d, "value"), "componentsData"):
            cd = get(e, "componentData"); t = get(cd, "type"); data = get(cd, "data")
            if t == "Focus":
                set_(get(e, "bounds"), "bounds", SMALL["Focus"])
            elif t == "Knob":
                set_(get(e, "bounds"), "bounds", SMALL["Knob"])
                set_(data, "filmStrip", get(data, "filmStrip").replace(".png", "_s.png"))
            elif t == "Label":
                kind = get(data, "type")
                set_(get(e, "bounds"), "bounds", SMALL["Name" if kind == "Name" else "Value"])
                font_ = get(get(data, "textStyle"), "font")
                set_(font_, "height", 18.0 if kind == "Name" else 22.0)
        defs.append(d)
    for key in ("knobUni", "knobBi", "knobUniMenu"):   # 0.35: medium knobs, larger name and value (EQ)
        if any(get(d, "key") == key + "M" for d in defs):
            continue
        d = copy.deepcopy(next(x for x in defs if get(x, "key") == key))
        set_(d, "key", key + "M")
        for e in get(get(d, "value"), "componentsData"):
            cd = get(e, "componentData"); t = get(cd, "type"); data = get(cd, "data")
            if t == "Focus":
                set_(get(e, "bounds"), "bounds", MEDIUM["Focus"])
            elif t == "Knob":
                set_(get(e, "bounds"), "bounds", MEDIUM["Knob"])
                set_(data, "filmStrip", get(data, "filmStrip").replace(".png", "_s.png"))
            elif t == "Label":
                kind = get(data, "type")
                set_(get(e, "bounds"), "bounds", MEDIUM["Name" if kind == "Name" else "Value"])
                set_(get(get(data, "textStyle"), "font"), "height", 24.0 if kind == "Name" else 28.0)
        defs.append(d)
    for t in tabs:
        name = get(t, "tabName")
        comps = get(get(t, "componentDefinition"), "componentsData")
        if name == "EQ":   # 0.35: the curve on top; per band its shape above a column of four medium knobs (larger text)
            rects = []
            for e in comps:
                cd = get(e, "componentData"); nm = get(cd, "name")
                if len(nm) > 4 and nm[:2] == "EQ" and nm[2].isdigit() and get(cd, "type") in ("knobUni", "knobBi", "knobUniMenu"):
                    b = int(nm[2]) - 1
                    f = ["Type", "Freq", "Width", "Gain"].index(nm[4:])
                    set_(cd, "type", get(cd, "type") + "M")
                    set_(get(e, "bounds"), "bounds", "%d %d %d %d" % (23 + b * 315, EQ_KY + f * EQ_KH, MEDIUM_W, EQ_KH - 4))
            for b in range(4):
                comps.append(P(strip("eq%d icon" % (b + 1), "tk_ic_eqw.png", len(EQ_TYPES), prm("Ic EQ%d" % (b + 1)),
                                     rect(23 + b * 315, EQ_IY, MEDIUM_W, ICH))))
                rects.append("%d %d %d %d" % (16 + b * 315, EQ_IY - 1, 312, EQ_KY + 4 * EQ_KH - EQ_IY + 1))
            set_(t, "qlinkBoundsData", rects)
            done.append("EQ small knobs")
        elif name == "MIXER":
            add = page_mixer(prm)
            comps.extend(P(add))
            set_(t, "qlinkBoundsData", ["%d 0 320 628" % (320 * b) for b in range(4)])
            done.append("MIXER +%d" % len(add))
        elif name == "STRETCH":   # 0.38: the waveform (as on WAVE) with a ruler: time from Start, or bar.beat.tick when stretched
            add = page_stretch(prm)
            comps.extend(P(add))
            done.append("STRETCH +%d" % len(add))
        elif name == "FX":
            comps.append(P(label("inst", "Value", prm("Inst Name"), rect(GX, 0, 700, 33), 26.0, "ffffffff")))
            comps.append(P(image("chain", "0", rect(40, 36, 1200, 150), "tk_chain.png")))   # 0.38: order of the effects
        elif name == "KITS":
            # 0.49: three short rows (4 columns, as the Q-Links), the names, and a keyboard for the name below
            place = {"Kit Bank": (16, 0, 300, 96), "Kit Prog": (336, 0, 300, 96), "Load Kit": (656, 17, 290, 62), "Save Kit": (976, 17, 290, 62),
                     "PC Rx": (16, 100, 300, 96), "Kit State": (336, 100, 300, 96), "Kit FX": (656, 117, 290, 62), "Auto Load": (976, 117, 290, 62),
                     "Save Kit As": (16, 200, 290, 56), "Rename Kit": (336, 200, 290, 56), "Rename Bank": (656, 200, 290, 56)}
            for e in comps:
                cd = get(e, "componentData"); nm = get(cd, "name")
                if nm in place:
                    set_(get(e, "bounds"), "bounds", "%d %d %d %d" % place[nm])
                if nm == "kit name":
                    set_(get(e, "bounds"), "bounds", "24 260 1240 34")
                    set_(get(get(get(cd, "data"), "textStyle"), "font"), "height", 26.0)
            comps.append(P(label("edit name", "Value", prm("Edit Name"), rect(24, 294, 1240, 36), 30.0, "ff4ce06a")))
            comps.append(P(image("kbd", "0", rect(KBX, KBY, KBW, KBH), "tk_kbd.png")))
            comps.append(P(xypad("kb touch", "ResetOnGestureEnd/" + prm("KB X"), "ResetOnGestureEnd/" + prm("KB Y"), "tk_none.png", rect(KBX, KBY, KBW, KBH))))
            rows = [("Kit Bank", "Kit Prog", "Load Kit", "Save Kit"), ("PC Rx", "Kit State", "Kit FX", "Auto Load"),
                    ("Save Kit As", "Rename Kit", "Rename Bank")]
            bb = {get(get(e, "componentData"), "name"): [int(v) for v in get(get(e, "bounds"), "bounds").split()] for e in comps}
            rects = []
            for row in rows:
                bs = [bb[n] for n in row if n in bb]
                x0 = min(b[0] for b in bs) - 1; y0 = min(b[1] for b in bs) - 1
                x1 = max(b[0] + b[2] for b in bs) + 1; y1 = max(b[1] + b[3] for b in bs) + 1
                x0, y0, x1, y1 = max(x0, 0), max(y0, 0), min(x1, 1280), min(y1, 628)
                rects.append("%d %d %d %d" % (x0, y0, x1 - x0, y1 - y0))
            set_(t, "qlinkBoundsData", rects)
        if name not in ("WAVE", "AMP ENV", "STRETCH", "FILTER", "EQ", "LFO 1", "LFO 2", "LFO 3", "LFO", "MIXER", "DELAY", "REVERB", "CHORUS", "MASTER FX", "SC A", "SC B", "SIDECHAIN", "GEN", "MUTE", "KITS", "SIMILAR"):
            comps.append(P(label("probe o", "Value", prm("Probe O"), rect(1180, 2, 90, 30), 22.0, "00000000")))
        if name in ("KITS", "SIMILAR"):   # 0.47: their own probes (the pad banks C, E, G act on these pages)
            comps.append(P(label("probe k", "Value", prm("Probe K" if name == "KITS" else "Probe Si"), rect(1100, 210, 90, 30) if name == "KITS" else rect(1180, 2, 90, 30), 22.0, "00000000")))


TINY = {"Focus": "0 0 76 66", "Knob": "15 0 46 46", "Value": "0 46 76 20"}


def make_tiny_knobs(out):
    for src in ("knob_uni.png", "knob_bi.png"):
        im = Image.open(os.path.join(out, src))
        n = im.height // im.width
        w = im.width
        sm = Image.new("RGBA", (46, 46 * n), (0, 0, 0, 0))
        for f in range(n):
            sm.paste(im.crop((0, f * w, w, (f + 1) * w)).resize((46, 46), Image.LANCZOS), (0, f * 46))
        sm.save(os.path.join(out, src.replace(".png", "_t.png")))


def bigger_labels(tui, done):
    """0.58: larger knob texts (name 26 -> 28, value 30 -> 33; the small knobs 18 / 22 -> 20 / 24), still inside their boxes"""
    defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
    n = 0
    for dd in defs:
        for e in get(get(dd, "value"), "componentsData"):
            cd = get(e, "componentData")
            if get(cd, "type") != "Label":
                continue
            fnt = get(get(get(cd, "data"), "textStyle"), "font")
            h = get(fnt, "height")
            new = {26.0: 28.0, 30.0: 33.0, 18.0: 20.0, 22.0: 24.0}.get(h)
            box = get(get(e, "bounds"), "bounds").split()
            if new and int(box[3]) >= new + 6:
                set_(fnt, "height", new); n += 1
    done.append("bigger knob texts %d" % n)


def switch_png(out, name, spec):
    """0.58, drawn as TerraContour's choice buttons:
      ("seg", caption, (a, b), w, h, i): the name small above two segments with the two choices, the chosen one blue;
      ("pill", caption, (off, on), w, h, i): the name small, the value below it, a pill toggle on the right;
      ("word", "", WORD, w, h, lit): one key with its word (MUTE / SOLO pads), blue when on."""
    kind, caption, choices, w, h, idx = spec
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    if kind == "word":
        lit = bool(idx)
        d.rounded_rectangle([1, 1, w - 2, h - 2], radius=10, fill=ACCENT if lit else SEG_OFF,
                            outline=(0xff, 0xff, 0xff, 0xff) if lit else SEG_EDGE, width=2)
        word = choices
        fb = fit_font(d, word, 25 if len(word) <= 9 else 20, w - 12)
        if d.textlength(word, font=fb) > w - 12 and " " in word:   # a narrow key: two lines
            lines = word.split(" ", 1); fb = fit_font(d, max(lines, key=len), 20, w - 12)
            ctext(d, (0, 0, w, h / 2 + 2), lines[0], fb, (0xff, 0xff, 0xff, 0xff)); ctext(d, (0, h / 2 - 2, w, h), lines[1], fb, (0xff, 0xff, 0xff, 0xff))
        else:
            ctext(d, (0, 0, w, h), word, fb, (0xff, 0xff, 0xff, 0xff) if lit else SEG_TXT)
        im.save(os.path.join(out, name)); return
    cap_h = 26 if h >= 60 and caption else 0
    if cap_h:
        ctext(d, (4, 0, w, cap_h), caption, fit_font(d, caption, 18, w - 8, bold=False), CAPTION, align="left")
    y0, y1 = cap_h + 2, h - 2
    if kind == "seg":
        gap = 6; sw = (w - 2 - gap) / 2
        for k in range(2):
            x0 = 1 + k * (sw + gap); on = k == idx
            d.rounded_rectangle([x0, y0, x0 + sw, y1], radius=7, fill=ACCENT if on else SEG_OFF,
                                outline=ACCENT if on else SEG_EDGE, width=2)
            t = choices[k]
            ctext(d, (x0, y0, x0 + sw, y1), t, fit_font(d, t, 21, sw - 10), (0xff, 0xff, 0xff, 0xff) if on else SEG_TXT)
    else:   # pill
        on = bool(idx)
        ph, pw = min(32, y1 - y0), 62
        px1 = w - 4; px0 = px1 - pw; py0 = y0 + ((y1 - y0) - ph) / 2; py1 = py0 + ph
        d.rounded_rectangle([px0, py0, px1, py1], radius=ph / 2, fill=ACCENT if on else (0x3a, 0x3c, 0x42, 0xff),
                            outline=ACCENT if on else SEG_EDGE, width=2)
        r = ph / 2 - 4; cx = px1 - ph / 2 if on else px0 + ph / 2; cy = (py0 + py1) / 2
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(0xf4, 0xf4, 0xf4, 0xff) if on else (0xa8, 0xa8, 0xb0, 0xff))
        t = choices[1 if on else 0]
        ctext(d, (4, y0, px0 - 6, y1), t, fit_font(d, t, 23, px0 - 12), (0xff, 0xff, 0xff, 0xff), align="left")
    im.save(os.path.join(out, name))


def post033(tui, tabs, prm, pinfo, done):
    """tiny knobs for the mixer; every remaining two-state switch becomes a button with its words inside"""
    defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
    for key in ("knobBi", "knobUni"):
        tkey = key.replace("knob", "knobTiny")
        if any(get(d, "key") == tkey for d in defs):
            continue
        d = copy.deepcopy(next(x for x in defs if get(x, "key") == key))
        set_(d, "key", tkey)
        keep = []
        for e in get(get(d, "value"), "componentsData"):
            cd = get(e, "componentData"); t = get(cd, "type"); data = get(cd, "data")
            if t == "Focus":
                set_(get(e, "bounds"), "bounds", TINY["Focus"])
            elif t == "Knob":
                set_(get(e, "bounds"), "bounds", TINY["Knob"]); set_(data, "filmStrip", get(data, "filmStrip").replace(".png", "_t.png"))
            elif t == "Label":
                if get(data, "type") == "Name":
                    continue
                set_(get(e, "bounds"), "bounds", TINY["Value"])
                set_(get(get(data, "textStyle"), "font"), "height", 15.0)
                set_(get(data, "textStyle"), "justification", "horizontallyCentred verticallyCentred")
            keep.append(e)
        set_(get(d, "value"), "componentsData", keep)
        defs.append(d)
    images = {}
    n = 0
    converted = set()
    for t in tabs:
        for e in get(get(t, "componentDefinition"), "componentsData"):
            cd = get(e, "componentData")
            if get(cd, "type") not in ("toggle", "radio2"):
                continue
            try:
                h = get(get(get(e, "handle remapping"), "map")[0], "value")
            except (KeyError, IndexError):
                continue
            if not h.startswith("Parameter "):
                continue
            p = pinfo.get(int(h.split()[1]))
            if not p or len(p.get("choices") or []) != 2:
                continue
            nm, ch = p["name"], p["choices"]
            slug = nm.lower().replace(" ", "_")
            b = get(get(e, "bounds"), "bounds").split()
            w, hh = min(int(b[2]) - 24, 230), min(int(b[3]) - 24, 72)
            off, on = "tk_sw_%s.png" % slug, "tk_sw_%s_on.png" % slug
            cap = nm.split(" ", 1)[1] if nm[:1] == "L" and nm[1:2].isdigit() and " " in nm else nm   # "L1 Sync" -> Sync
            if ((nm.startswith("Mute ") or nm.startswith("Solo ")) and nm[-2:].isdigit()) or w < 120:   # pads of MUTE / MIXER: a key with its word
                word = (nm.split()[0] if nm[-2:].isdigit() else nm).upper()
                images[off] = ("word", "", word, w, hh, 0); images[on] = ("word", "", word, w, hh, 1)
            elif ch[0] == "Off" and ch[1] == "On":   # 0.58: on / off: TerraContour's pill
                images[off] = ("pill", cap, tuple(ch), w, hh, 0); images[on] = ("pill", cap, tuple(ch), w, hh, 1)
            else:                # 0.58: two choices: two segments, the chosen one blue
                images[off] = ("seg", cap, tuple(ch), w, hh, 0); images[on] = ("seg", cap, tuple(ch), w, hh, 1)
            set_(cd, "type", "Button")
            set_(cd, "data", P({"version": 2, "onImage": on, "offImage": off, "buttonId": 1, "numButtonsInGroup": 1,
                                "handleName": "Data", "gestureBehaviour": "Instant"}))
            n += 1
            converted.add(get(cd, "name"))
    # the segment captions of the converted switches go (the words are in the button now)
    for t in tabs:
        comps = get(get(t, "componentDefinition"), "componentsData")
        comps[:] = [e for e in comps if not any(get(get(e, "componentData"), "name").startswith(c + " seg ") for c in converted)]
    done.append("text switches %d" % n)
    return images


FX_PICTURE = {"FILTER": 195, "DELAY": 155, "REVERB": 155, "CHORUS": 155, "FX": 155, "SC A": 155, "SC B": 155, "SIDECHAIN": 155, "MASTER FX": 155}   # 0.34: knobs moved down under the picture
XH, XRY, XRH = 96, 134, 24                     # 0.35: effect picture height, its time ruler (top, height)
XCOLS, XCW = 96, 9                              # 0.39: effect picture columns (12 per beat), width
XW = XCOLS * XCW                                # 864
RULER_SEC = [0.25, 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0]   # = kRulerSec in MPCtakt.cpp (frames 2..9)
RULER_BARS = [1, 2, 4, 8]                                 # = kRulerBars (frames 10..13, 0.55)


def make_xruler(out):
    """0.35: rulers under the DELAY / REVERB pictures: frame 0 empty, 1 = two bars (bar.beat), 2.. = time spans"""
    import math
    n = 2 + len(RULER_SEC) + len(RULER_BARS)
    im = Image.new("RGBA", (XW, XRH * n), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    ft = font(14, bold=False)
    def tick(y0, x, major, text):
        x = int(round(x))
        d.line([(x, y0), (x, y0 + (7 if major else 3))], fill=(0x9a, 0x9a, 0xa0, 0xff) if major else (0x5a, 0x5a, 0x60, 0xff), width=1)
        if text:
            tw = d.textlength(text, font=ft)
            d.text((min(XW - tw - 1, max(1, x - tw / 2)), y0 + 7), text, fill=TXT, font=ft)
    for f in range(1, n):
        y0 = f * XRH
        d.rectangle([0, y0, XW - 1, y0 + XRH - 1], fill=(0x14, 0x14, 0x16, 0xff))
        if f == 1:   # 2 bars of 4 beats, sixteenths in between
            for q in range(0, 33):
                x = q / 32.0 * (XW - 1)
                if q % 4 == 0:
                    b = q // 4
                    tick(y0, x, True, ("%d" % (b // 4 + 1)) if b % 4 == 0 else ("%d.%d" % (b // 4 + 1, b % 4 + 1)))
                else:
                    tick(y0, x, False, "")
        elif f >= 2 + len(RULER_SEC):   # 0.55: bars.beats.ticks (Rev Sync): 1, 2, 4, 8 bars of 4/4
            bars = RULER_BARS[f - 2 - len(RULER_SEC)]
            beats = bars * 4
            sub = 4 if bars == 1 else 2 if bars == 2 else 1
            for q in range(0, beats * sub + 1):
                x = q / float(beats * sub) * (XW - 1)
                if q % sub:
                    tick(y0, x, False, "")
                    continue
                b = q // sub
                lab_every = 1 if bars <= 2 else 4 if bars == 4 else 8
                tick(y0, x, b % 4 == 0, ("%d.%d.000" % (b // 4 + 1, b % 4 + 1)) if b % lab_every == 0 else "")
        else:
            span = RULER_SEC[f - 2]
            step = {0.25: 0.05, 0.5: 0.1, 1.0: 0.2, 2.0: 0.25, 4.0: 0.5, 8.0: 1.0, 16.0: 2.0, 32.0: 4.0}[span]
            k = 0
            while k * step <= span + 1e-9:
                t = k * step
                lab = ("%d ms" % round(t * 1000)) if span <= 1.0 else (("%g s" % t) if t else "0")
                tick(y0, t / span * (XW - 1), True, lab if (k % (2 if span in (2.0, 4.0) else 1) == 0) else "")
                if k * step + step / 2 <= span:
                    tick(y0, (t + step / 2) / span * (XW - 1), False, "")
                k += 1
    im.save(os.path.join(out, "tk_xruler.png"))


def post034(tui, tabs, prm, done):
    defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
    if not any(get(d, "key") == "textMenu" for d in defs):   # MIXER Out: its value as large centred text, a menu to change it
        d = copy.deepcopy(next(x for x in defs if get(x, "key") == "knobUniMenu"))
        set_(d, "key", "textMenu")
        keep = []
        for e in get(get(d, "value"), "componentsData"):
            cd = get(e, "componentData"); t = get(cd, "type"); data = get(cd, "data")
            if t == "Focus":
                set_(get(e, "bounds"), "bounds", "0 0 76 34"); keep.append(e)
            elif t == "Label" and get(data, "type") == "Value":
                set_(get(e, "bounds"), "bounds", "0 0 76 34")
                set_(get(get(data, "textStyle"), "font"), "height", 19.0)
                set_(get(data, "textStyle"), "justification", "horizontallyCentred verticallyCentred")
                keep.append(e)
        set_(get(d, "value"), "componentsData", keep)
        defs.append(d)
    for t in tabs:
        name = get(t, "tabName")
        comps = get(get(t, "componentDefinition"), "componentsData")
        if name in ("SC A", "SC B", "SIDECHAIN"):   # 0.39: 16 controls in 4 tight rows under the picture
            rows = {45: 192, 196: 301, 346: 410, 497: 519}
            for e in comps:
                try:
                    m = get(get(e, "handle remapping"), "map")
                except KeyError:
                    continue
                b = get(get(e, "bounds"), "bounds").split()
                if m and int(b[1]) in rows:
                    set_(get(e, "bounds"), "bounds", "%s %d %s %s" % (b[0], rows[int(b[1])], b[2], b[3]))
            qb = [r.split() for r in get(t, "qlinkBoundsData")]
            set_(t, "qlinkBoundsData", ["%s %d %s %d" % (r[0], 190 + i * 109, r[2], 109) for i, r in enumerate(qb)])
        elif name in FX_PICTURE:
            dy = FX_PICTURE[name]
            for e in comps:
                try:
                    m = get(get(e, "handle remapping"), "map")
                except KeyError:
                    continue
                if m:
                    b = get(get(e, "bounds"), "bounds").split()
                    set_(get(e, "bounds"), "bounds", "%s %d %s %s" % (b[0], int(b[1]) + dy, b[2], b[3]))
            qb = [r.split() for r in get(t, "qlinkBoundsData")]
            set_(t, "qlinkBoundsData", ["%s %d %s %s" % (r[0], int(r[1]) + dy, r[2], r[3]) for r in qb])
        if name in ("DELAY", "REVERB", "CHORUS", "MASTER FX", "SC A", "SC B", "SIDECHAIN"):
            probe = {"DELAY": "Probe D", "REVERB": "Probe R", "CHORUS": "Probe C", "MASTER FX": "Probe MV", "SC A": "Probe SA", "SC B": "Probe SB", "SIDECHAIN": "Probe SV"}[name]
            add = [label("probe", "Value", prm(probe), rect(1180, 2, 90, 30), 22.0, "00000000"),
                   image("fx bg", "ff1a1a1c", rect(GCX, 38, XW, XH))]
            for k in range(XCOLS):   # 0.39: 96 columns of 9 px (12 per beat over 2 bars)
                add.append(strip("x%02d" % k, "tk_gcol_x.png", GFRAMES, prm("XC%02d" % k), rect(GCX + k * XCW, 38, XCW, XH)))
            add.append(strip("x ruler", "tk_xruler.png", 2 + len(RULER_SEC) + len(RULER_BARS), prm("X Ruler"), rect(GCX, XRY, XW, XRH)))
            add.append(label("fx info", "Value", prm("FX Info"), rect(GCX, 160, 1080 - GCX, 30), 22.0, "ffbdbdbd"))
            if name == "MASTER FX":   # 0.55: one page, DELAY / REVERB / CHORUS chosen by MFX Sel
                for i, t in enumerate(("dly", "rev", "cho")):
                    add.append(entry("mfx sel %s" % t, "Button", {"version": 2, "onImage": "tk_sel_%s_on.png" % t, "offImage": "tk_sel_%s.png" % t,
                                                                 "buttonId": i, "numButtonsInGroup": 3, "handleName": prm("MFX Sel"), "gestureBehaviour": "Instant"},
                                     rect(SEL_RX, SEL_RY + i * SEL_RDY, SEL_W, SEL_H)))
            if name in ("SC A", "SC B", "SIDECHAIN"):   # 0.39: play head over the curve, trigger lamp at the right
                g = "V" if name == "SIDECHAIN" else name[-1]
                if name == "SIDECHAIN":   # 0.54: one page, sidechain A or B chosen by SC Sel
                    for i, t in enumerate(("a", "b")):
                        add.append(entry("sc sel %s" % t, "Button", {"version": 2, "onImage": "tk_sel_%s_on.png" % t, "offImage": "tk_sel_%s.png" % t,
                                                                    "buttonId": i, "numButtonsInGroup": 2, "handleName": prm("SC Sel"), "gestureBehaviour": "Instant"},
                                         rect(SEL_RX, SEL_RY + i * SEL_RDY, SEL_W, SEL_H)))
                add.append(xypad("sc head", prm("H SC " + g), FIXED_MID, "tk_schead.png", rect(GCX - 1, 38, XW + 3, XH)))
                add.append(strip("sc lamp", "tk_lamp.png", 2, prm("SC Lamp " + g), rect(SEL_RX + (SEL_W - 40) // 2, SEL_RY + 2 * SEL_RDY + 4, 40, 40)))
            comps.extend(P(add))
            done.append("%s picture" % name)


LIST_MAX = 40
LIST_MW = 22
LIST_IMAGES = []   # (index, choices) of the list overlays, drawn by list_pngs


def list_geometry(n):
    """n choices -> (n, rect of the list picture in the 1280 x 800 overlay, row height)"""
    rowh = max(17, min(44, 680 // n))
    w, h = 380, rowh * n
    return n, (880, 110 + max(0, (680 - h) // 2), w, h), rowh


def list_pngs(out):
    for li, vals in LIST_IMAGES:
        n, (lx, ly, w, h), rowh = list_geometry(len(vals))
        fs = max(15, min(26, rowh - 6))
        ft = font(fs, bold=False)
        im = Image.new("RGBA", (w, h), (0x24, 0x24, 0x27, 0xff)); d = ImageDraw.Draw(im)
        for k, v in enumerate(vals):
            y = k * rowh
            if k % 2:
                d.rectangle([0, y, w - 1, y + rowh - 1], fill=(0x2c, 0x2c, 0x30, 0xff))
            d.text((10, y + (rowh - fs) / 2 - 2), str(v), fill=(0xee, 0xee, 0xee, 0xff), font=ft)
        im.save(os.path.join(out, "tk_list_%d.png" % li))
        mk = Image.new("RGBA", (LIST_MW, h * n), (0, 0, 0, 0)); dm = ImageDraw.Draw(mk)
        for k in range(n):
            y0 = k * h + k * rowh
            dm.polygon([(2, y0 + 3), (LIST_MW - 3, y0 + rowh / 2), (2, y0 + rowh - 3)], fill=(0x3a, 0x86, 0xf0, 0xff))
        mk.save(os.path.join(out, "tk_listm_%d.png" % li))


GEN_X0, GEN_DX, GEN_Y0, GEN_DY = 540, 185, 34, 124   # 0.41: GEN: the 16 pad cells (small knob + Change / Keep button)
GEN_PADS = [13, 14, 15, 16, 9, 10, 11, 12, 5, 6, 7, 8, 1, 2, 3, 4]


def pre041(tui, tabs, prm, done, params=None):
    """0.41, before the push buttons are made: GEN gets Style, Key, New Kit and Generate beside its 16 type knobs"""
    # 0.42.1: Style and Key added here have no replacementStrings from the generator: without them the MPC turns them
    # in 1/100ths (not step by step) and they open no list. Add them from the parameters' choices.
    reps = get(get(tui, "pageData"), "replacementStrings")
    for pp in params or []:
        if pp.get("name") in ("Gen Style", "Gen Key") and pp.get("choices"):
            key = prm(pp["name"])
            if not any(get(e, "key") == key for e in reps):
                reps.append(P({"key": key, "value": list(pp["choices"])}))
    def knob_entry(name, ktype, handle, r):
        return P({"version": 2, "componentData": {"version": 1, "name": name, "type": ktype, "data": {"version": 1, "handleName": "Data"}},
                  "handle remapping": {"version": 1, "map": [{"key": "Data", "value": handle}]},
                  "bounds": {"version": 1, "acceptsHWFocus": "Yes", "showWhenDataModelInvalid": "Hide", "whenVisible": "Always",
                             "boundsType": "Absolute", "bounds": r}})
    for t in tabs:
        if get(t, "tabName") == "STRETCH":   # 0.54: Orig BPM halved / doubled, under the Orig BPM knob
            comps = get(get(t, "componentDefinition"), "componentsData")
            ob = next(get(get(e, "bounds"), "bounds") for e in comps if get(get(e, "componentData"), "name") == "Orig BPM")
            bx, by, bw_, bh = map(int, ob.split())
            # beside it, where TS Loop was; TS Loop and TS Sync smaller, one above the other in the last column
            for e in comps:
                nm = get(get(e, "componentData"), "name")
                # 0.55: as tall as the room allows (down to the next row of knobs, 497)
                if nm == "TS Loop": set_(get(e, "bounds"), "bounds", rect(bx + 2 * 320, by, 278, 72))
                if nm == "TS Sync": set_(get(e, "bounds"), "bounds", rect(bx + 2 * 320, by + 76, 278, 72))
            comps.append(knob_entry("BPM /2", "toggle", prm("BPM /2"), rect(bx + 320, by + 10, 136, 84)))
            comps.append(knob_entry("BPM x2", "toggle", prm("BPM x2"), rect(bx + 462, by + 10, 136, 84)))
            done.append("STRETCH /2 x2")
            continue
        if get(t, "tabName") != "GEN":
            continue
        comps = get(get(t, "componentDefinition"), "componentsData")
        comps.append(knob_entry("Gen Style", "knobUniMenu", prm("Gen Style"), rect(23, 26, 480, 100)))
        comps.append(knob_entry("Gen Key", "knobUniMenu", prm("Gen Key"), rect(23, 128, 480, 100)))
        # 0.46: three ways to change the pads that are not Keep, and what changes (the sample, or the sample and its settings)
        # 0.54: + RANDOM (a sound of the pad's type from the library)
        comps.append(knob_entry("New Kit", "toggle", prm("New Kit"), rect(12, 236, 126, 84)))
        comps.append(knob_entry("Generate", "toggle", prm("Generate"), rect(136, 236, 126, 84)))
        comps.append(knob_entry("Gen Similar", "toggle", prm("Gen Similar"), rect(260, 236, 126, 84)))
        comps.append(knob_entry("Gen Random", "toggle", prm("Gen Random"), rect(384, 236, 126, 84)))
        comps.append(knob_entry("Gen Scope", "toggle", prm("Gen Scope"), rect(18, 322, 488, 92)))
        done.append("GEN +7")


def pngs054(out):
    """0.54: the spectrum bars (FILTER, EQ) and the LFO 1 / 2 / 3, SC A / B selectors"""
    for tag, h in (("f", FGH), ("e", EGH)):
        im = Image.new("RGBA", (30, h * (SPEC_LEVELS + 1)), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
        for fr in range(1, SPEC_LEVELS + 1):
            y0 = fr * h; top = y0 + h - max(2, round(h * fr / SPEC_LEVELS))
            d.rectangle([3, top, 26, y0 + h - 1], fill=(0x2e, 0x6c, 0xb0, 0x70))
            d.rectangle([3, top, 26, top + 1], fill=(0x7f, 0xd4, 0xff, 0xc0))
        im.save(os.path.join(out, "tk_spec_%s.png" % tag))
        im = Image.new("RGBA", (30, h * (SPEC_LEVELS + 1)), (0, 0, 0, 0)); d = ImageDraw.Draw(im)   # 0.58: before the stage
        for fr in range(1, SPEC_LEVELS + 1):
            y0 = fr * h; top = y0 + h - max(2, round(h * fr / SPEC_LEVELS))
            d.rectangle([1, top, 28, y0 + h - 1], fill=(0xd0, 0xd0, 0xd8, 0x1c), outline=(0xb8, 0xb8, 0xc0, 0x90), width=1)
            d.rectangle([1, top, 28, top + 1], fill=(0xe8, 0xe8, 0xf0, 0xd0))
        im.save(os.path.join(out, "tk_specp_%s.png" % tag))
        lg = Image.new("RGBA", (190, 32), (0, 0, 0, 0)); d = ImageDraw.Draw(lg)   # the legend: grey before, blue after
        d.rectangle([2, 9, 16, 23], fill=(0xd0, 0xd0, 0xd8, 0x30), outline=(0xe8, 0xe8, 0xf0, 0xd0)); ctext(d, (22, 0, 100, 32), "before", font(15, bold=False), (0xc8, 0xc8, 0xcc, 0xff), align="left")
        d.rectangle([96, 9, 110, 23], fill=(0x2e, 0x6c, 0xb0, 0xff), outline=(0x7f, 0xd4, 0xff, 0xff)); ctext(d, (116, 0, 190, 32), "after", font(15, bold=False), (0xc8, 0xc8, 0xcc, 0xff), align="left")
        lg.save(os.path.join(out, "tk_speclegend_%s.png" % tag))
    for key, txt in (("l1", "LFO 1"), ("l2", "LFO 2"), ("l3", "LFO 3"), ("a", "SC A"), ("b", "SC B"), ("dly", "DELAY"), ("rev", "REVERB"), ("cho", "CHORUS")):
        for on in (False, True):
            im = Image.new("RGBA", (SEL_W, SEL_H), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
            d.rounded_rectangle([1, 1, SEL_W - 2, SEL_H - 2], radius=8, fill=ACCENT if on else SEG_OFF,
                                outline=ACCENT if on else SEG_EDGE, width=2)   # 0.58: as TerraContour's choice buttons
            ctext(d, (0, 0, SEL_W, SEL_H), txt, fit_font(d, txt, 24, SEL_W - 12), (0xff, 0xff, 0xff, 0xff) if on else SEG_TXT)
            im.save(os.path.join(out, "tk_sel_%s%s.png" % (key, "_on" if on else "")))


def keep_pngs(out):
    for on in (False, True):
        im = Image.new("RGBA", (172, 48), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
        fill = (0xc8, 0x8a, 0x10, 0xff) if on else (0x2a, 0x2a, 0x2e, 0xff)
        d.rounded_rectangle([1, 1, 170, 46], radius=8, fill=fill, outline=(0xff, 0xc8, 0x50, 0xff) if on else SEG_EDGE, width=2)
        txt = "KEEP" if on else "CHANGE"
        ctext(d, (0, 0, 172, 48), txt, font(22), (0x10, 0x10, 0x10, 0xff) if on else SEG_TXT)
        im.save(os.path.join(out, "tk_keep_on.png" if on else "tk_keep.png"))


def post041(tui, tabs, prm, done):
    """0.41: GEN in one page (pads toggle Change / Keep), MUTE page (pads: tap = mute, long press = solo)"""
    for t in tabs:
        name = get(t, "tabName")
        comps = get(get(t, "componentDefinition"), "componentsData")
        if name == "GEN":
            rects = []
            for e in comps:
                cd = get(e, "componentData"); nm = get(cd, "name")
                if nm.startswith("Gen ") and nm[4:].isdigit():
                    k = int(nm[4:]); i = GEN_PADS.index(k); row, col = divmod(i, 4)
                    set_(cd, "type", "knobUniMenuS")
                    set_(get(e, "bounds"), "bounds", rect(GEN_X0 + col * GEN_DX, GEN_Y0 + row * GEN_DY, 172, 66))
            add = [label("probe g", "Value", prm("Probe G"), rect(1180, 596, 90, 30), 22.0, "00000000"),
                   label("gen info", "Value", prm("Gen Info"), rect(23, 420, 500, 40), 24.0, "ff4ce06a"),
                   text_label("gen help 1", "Bank C: Keep. E: new. G: similar.", rect(23, 466, 500, 34), 24.0),
                   text_label("gen help 2", "Similar: a near sound from the library.", rect(23, 502, 500, 34), 22.0),
                   text_label("gen help 3", "Then Save Kit (KITS).", rect(23, 538, 500, 34), 22.0)]
            for i, k in enumerate(GEN_PADS):
                row, col = divmod(i, 4)
                add.append(entry("keep %d" % k, "Button", {"version": 2, "onImage": "tk_keep_on.png", "offImage": "tk_keep.png", "buttonId": 1,
                                                         "numButtonsInGroup": 1, "handleName": prm("Gen Keep %02d" % k), "gestureBehaviour": "Instant"},
                                 rect(GEN_X0 + col * GEN_DX, GEN_Y0 + row * GEN_DY + 68, 172, 48)))
            for row in range(4):
                rects.append("%d %d %d %d" % (GEN_X0 - 8, GEN_Y0 + row * GEN_DY - 4, 4 * GEN_DX - 5, GEN_DY - 2))
            set_(t, "qlinkBoundsData", rects)
            comps.extend(P(add))
            done.append("GEN one page")
        if name == "MUTE":
            add = [label("probe mu", "Value", prm("Probe Mu"), rect(1180, 2, 90, 30), 22.0, "00000000")]
            for e in comps:
                cd = get(e, "componentData"); nm = get(cd, "name")
                if nm.startswith("Mute "):
                    k = int(nm[5:]); i = GEN_PADS.index(k); row, col = divmod(i, 4)
                    x, y = 23 + col * 310, 40 + row * 146
                    set_(get(e, "bounds"), "bounds", rect(x, y + 34, 230, 72))
                    add.append(label("name %d" % k, "Value", prm("Pad Name %02d" % k), rect(x, y, 280, 30), 22.0, "ffffffff"))
                    add.append(entry("solo %d" % k, "Button", {"version": 2, "onImage": "tk_mx_s_on.png", "offImage": "tk_mx_s.png", "buttonId": 1,
                                                             "numButtonsInGroup": 1, "handleName": prm("Solo %02d" % k), "gestureBehaviour": "Instant"},
                                     rect(x + 238, y + 46, 70, 48)))
            add.append(text_label("mute help", "Bank C mute, E solo, G mute while held", rect(700, 2, 470, 30), 22.0))
            set_(t, "qlinkBoundsData", ["%d %d %d %d" % (13, 34 + r * 146, 1258, 118) for r in range(4)])
            comps.extend(P(add))
            done.append("MUTE page")


# ---- page SIMILAR (0.44): the nearest sounds of Cur Pad's reference on the left, the library's folders on the right ----
SLX, SLY, SLW, SRH, SROWS = 16, 44, 796, 46, 8        # result list
KBX, KBY, KBW, KBH = 16, 332, 1248, 292             # 0.49: the KITS keyboard (4 rows of 12 keys = kKbRows in MPCtakt.cpp)
HUES = [(0x2c, 0x2c, 0x30, 0xff), (0xe5, 0x39, 0x35, 0xff), (0xfb, 0x8c, 0x00, 0xff), (0xfd, 0xd8, 0x35, 0xff), (0xc0, 0xca, 0x33, 0xff),
        (0x43, 0xa0, 0x47, 0xff), (0x00, 0x89, 0x7b, 0xff), (0x00, 0xac, 0xc1, 0xff), (0x1e, 0x88, 0xe5, 0xff), (0x8e, 0x24, 0xaa, 0xff),
        (0xd8, 0x1b, 0x60, 0xff), (0xf4, 0x8f, 0xb1, 0xff), (0xe0, 0xe0, 0xe0, 0xff)]   # 0.50: none, Red ... White (= MPCtakt.cpp)
SBW = 72                                                # 0.46.1: the scroll strip at the list's right edge (wheel focus)
SPX, SPY, SPW, SPRH, SPROWS = 832, 44, 432, 46, 4     # folders list
SIM_BTN = {"Sim Prev": "< PREV", "Sim Next": "NEXT >", "Sim Load": "LOAD", "Sim Ref": "SET REF", "Sim Undo": "UNDO",
           "Sim Vary": "VARY KIT", "Src Add": "ADD", "Src Remove": "REMOVE", "Src On": "ON / OFF", "Src Scan": "SCAN"}


def sim_pngs(out):
    def lst(name, w, rows, rh):
        im = Image.new("RGBA", (w, rows * rh), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
        for k in range(rows):
            d.rectangle([0, k * rh, w - 1, (k + 1) * rh - 2], fill=(0x22, 0x22, 0x26, 0xff) if k % 2 == 0 else (0x1b, 0x1b, 0x1e, 0xff))
        d.rectangle([0, 0, w - 1, rows * rh - 1], outline=(0x3a, 0x3a, 0x40, 0xff), width=1)
        im.save(os.path.join(out, name))
    def bar(name, w, h):
        im = Image.new("RGBA", (w, h), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
        d.rounded_rectangle([1, 1, w - 2, h - 2], radius=6, fill=(0x3a, 0x86, 0xf0, 0x55), outline=(0x9c, 0xc6, 0xff, 0xff), width=2)
        im.save(os.path.join(out, name))
    lst("tk_simbg.png", SLW, SROWS, SRH); bar("tk_simsel.png", SLW - SBW, SRH - 2)
    # 0.46.1: the scroll strip: a track, arrows up and down, a grip, "WHEEL"
    H = SRH * SROWS
    im = Image.new("RGBA", (SBW, H), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    d.rounded_rectangle([4, 2, SBW - 5, H - 3], radius=10, fill=(0x2c, 0x2c, 0x32, 0xff), outline=(0x5a, 0x5a, 0x62, 0xff), width=2)
    cx = SBW // 2
    d.polygon([(cx, 18), (cx - 16, 44), (cx + 16, 44)], fill=(0x3a, 0x86, 0xf0, 0xff))
    d.polygon([(cx, H - 18), (cx - 16, H - 44), (cx + 16, H - 44)], fill=(0x3a, 0x86, 0xf0, 0xff))
    for k in range(3):
        y = H // 2 - 30 + k * 10
        d.line([(cx - 14, y), (cx + 14, y)], fill=(0x9a, 0x9a, 0xa0, 0xff), width=3)
    ft = font(15); txt = "WHEEL"; tw = d.textlength(txt, font=ft)
    d.text((cx - tw / 2, H // 2 + 6), txt, fill=(0x9a, 0x9a, 0xa0, 0xff), font=ft)
    im.save(os.path.join(out, "tk_simbar.png"))
    # 0.49: the KITS keyboard
    rows = ["1234567890-\b", "QWERTYUIOP_\1", "ASDFGHJKL.\2\3", "\4ZXCVBNM    "]
    special = {"\b": "DEL", "\1": "CLR", "\2": "<", "\3": ">", "\4": "Aa"}
    kw, kh = KBW / 12.0, KBH / 4.0
    im = Image.new("RGBA", (KBW, KBH), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    for r, row in enumerate(rows):
        c = 0
        while c < 12:
            ch = row[c]; span = 1
            if ch == " ": span = 12 - c
            x0, y0 = int(c * kw) + 3, int(r * kh) + 3
            x1, y1 = int((c + span) * kw) - 4, int((r + 1) * kh) - 4
            sp = ch in special or ch == " "
            d.rounded_rectangle([x0, y0, x1, y1], radius=10, fill=(0x2a, 0x2a, 0x30, 0xff) if sp else (0x3a, 0x3a, 0x40, 0xff), outline=(0x7a, 0x7a, 0x82, 0xff), width=2)
            txt = "SPACE" if ch == " " else special.get(ch, ch)
            ft = font(26 if len(txt) > 1 else 36, True)
            tw = d.textlength(txt, font=ft); fh = 26 if len(txt) > 1 else 36
            d.text(((x0 + x1) / 2 - tw / 2, (y0 + y1) / 2 - fh / 2 - 4), txt, fill=(0x3a, 0x86, 0xf0, 0xff) if sp else (0xee, 0xee, 0xee, 0xff), font=ft)
            c += span
    im.save(os.path.join(out, "tk_kbd.png"))
    # 0.50: pad colours, a film strip of 13 frames (0 = no sound) bound to Pad Hue NN / Cur Hue, stretched to its place
    im = Image.new("RGBA", (24, 24 * len(HUES)), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    for k, c in enumerate(HUES):
        d.rectangle([0, 24 * k, 23, 24 * k + 23], fill=c)
    im.save(os.path.join(out, "tk_hue.png"))
    # 0.44.2: analysis progress, 41 frames: 0 = nothing, 1 = the empty track (listing), 2..40 = 1/39 .. 39/39 filled
    fr, ph = 41, 8
    im = Image.new("RGBA", (SLW, fr * ph), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    for k in range(1, fr):
        y = k * ph
        d.rounded_rectangle([0, y + 1, SLW - 1, y + ph - 2], radius=3, fill=(0x30, 0x30, 0x36, 0xff))
        w = int(round((SLW - 2) * (k - 1) / (fr - 2)))
        if w > 2:
            d.rounded_rectangle([1, y + 1, w, y + ph - 2], radius=3, fill=(0xff, 0xd3, 0x4a, 0xff))
    im.save(os.path.join(out, "tk_simprog.png"))
    lst("tk_srcbg.png", SPW, SPROWS, SPRH); bar("tk_srcsel.png", SPW, SPRH - 2)


def sim_place():
    """0.45: left = the list, its keys, Same Type / Per Folder / Vary Amt / Analyse; right = the library, then the 5 weights"""
    bw, bh, bgap = 124, 66, 10
    half = SPW // 2
    return {"Sim Prev": (SLX + 0 * (bw + bgap), 458, bw, bh), "Sim Next": (SLX + 1 * (bw + bgap), 458, bw, bh),
            "Sim Load": (SLX + 2 * (bw + bgap), 458, bw, bh), "Sim Ref": (SLX + 3 * (bw + bgap), 458, bw, bh),
            "Sim Undo": (SLX + 4 * (bw + bgap), 458, bw, bh), "Sim Vary": (SLX + 5 * (bw + bgap), 458, bw + 2, bh),
            "Same Type": (SLX, 542, 100, 72), "Sim Type": (SLX + 104, 528, 136, 90), "Per Folder": (SLX + 244, 528, 180, 90), "Vary Amt": (SLX + 432, 528, 180, 90),
            "Analyse": (SLX + 620, 548, 176, 70),
            "Src Add": (SPX, 274, half - 4, 58), "Src Remove": (SPX + half + 4, 274, half - 4, 58),
            "Src On": (SPX, 338, half - 4, 58), "Src Scan": (SPX + half + 4, 338, half - 4, 58),
            "Timbre": (SPX, 406, half - 4, 70), "Tone": (SPX + half + 4, 406, half - 4, 70),
            "Shape": (SPX, 478, half - 4, 70), "Pitch Wt": (SPX + half + 4, 478, half - 4, 70),
            "Length": (SPX, 550, half - 4, 70), "Sim Browse": (SPX + half + 4, 550, half - 4, 70)}


def pre044(tui, tabs, prm, done):
    """0.44, before the push buttons are made: REMOVE, ON / OFF and Analyse beside the 16 Q-Link controls"""
    def knob_entry(name, ktype, handle, r):
        return P({"version": 2, "componentData": {"version": 1, "name": name, "type": ktype, "data": {"version": 1, "handleName": "Data"}},
                  "handle remapping": {"version": 1, "map": [{"key": "Data", "value": handle}]},
                  "bounds": {"version": 1, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Hide", "whenVisible": "Always",
                             "boundsType": "Absolute", "bounds": r}})
    reps = get(get(tui, "pageData"), "replacementStrings")
    gen1 = next((get(e, "value") for e in reps if get(e, "key") == prm("Gen 01")), None)   # 0.55: Sim Type = the GEN types
    for name, values in (("Analyse", ["When Stopped", "Always"]), ("Sim Type", ["Auto"] + list(gen1[1:]) if gen1 else None)):
        key = prm(name)
        if values and not any(get(e, "key") == key for e in reps):
            reps.append(P({"key": key, "value": values}))
    for t in tabs:
        if get(t, "tabName") != "SIMILAR":
            continue
        comps = get(get(t, "componentDefinition"), "componentsData")
        place = sim_place()
        comps.append(knob_entry("Src Remove", "toggle", prm("Src Remove"), rect(*place["Src Remove"])))
        comps.append(knob_entry("Src On", "toggle", prm("Src On"), rect(*place["Src On"])))
        comps.append(knob_entry("Analyse", "knobUniMenuS", prm("Analyse"), rect(*place["Analyse"])))
        comps.append(knob_entry("Sim Type", "knobUniMenuS", prm("Sim Type"), rect(*place["Sim Type"])))   # 0.55
        comps.append(knob_entry("Src Scan", "toggle", prm("Src Scan"), rect(*place["Src Scan"])))   # 0.45: off the Q-Links (Length took its place)
        for e in comps:   # final sizes now: the push buttons' pictures are drawn from them
            nm = get(get(e, "componentData"), "name")
            if nm in place:
                set_(get(e, "bounds"), "bounds", rect(*place[nm]))
        done.append("SIMILAR +3")


def post044(tui, tabs, prm, done):
    """0.44: page SIMILAR laid out (after the push buttons): list, bar, texts, touch surfaces; the data wheel on the list"""
    for t in tabs:
        if get(t, "tabName") != "SIMILAR":
            continue
        comps = get(get(t, "componentDefinition"), "componentsData")
        place = sim_place()
        for e in comps:
            cd = get(e, "componentData"); nm = get(cd, "name")
            if nm in place:
                set_(get(e, "bounds"), "bounds", rect(*place[nm]))
                if get(cd, "type") in ("knobUni", "knobUniMenu"):
                    set_(cd, "type", "knobUniMenuS" if get(cd, "type") == "knobUniMenu" else "knobUniS")
            if nm == "Sim Browse":
                set_(cd, "type", "knobSim")
            else:
                try:
                    set_(get(e, "bounds"), "acceptsHWFocus", "No")
                except KeyError:
                    pass
        add = [image("sim bg", "0", rect(SLX, SLY, SLW, SRH * SROWS), "tk_simbg.png"),
               xypad("sim sel", FIXED_MID, prm("Sim Sel"), "tk_simsel.png", rect(SLX, SLY + 1, SLW - SBW, SRH * (SROWS - 1) + SRH - 2)),
               label("sim query", "Value", prm("Sim Query"), rect(SLX, 4, SLW, 36), 24.0, "ffffffff"),
               strip("sim prog", "tk_simprog.png", 41, prm("Sim Prog"), rect(SLX, SLY + SRH * SROWS + 2, SLW, 8)),
               label("sim info", "Value", prm("Sim Info"), rect(SLX, 422, SLW, 34), 22.0, "ffffd34a"),
               text_label("lib title", "LIBRARY", rect(SPX, 4, 160, 36), 26.0, "ff3a86f0"),
               image("src bg", "0", rect(SPX, SPY, SPW, SPRH * SPROWS), "tk_srcbg.png"),
               xypad("src sel", FIXED_MID, prm("Src Sel"), "tk_srcsel.png", rect(SPX, SPY + 1, SPW, SPRH * (SPROWS - 1) + SPRH - 2)),
               label("src info", "Value", prm("Src Info"), rect(SPX, 232, SPW, 36), 22.0, "ff4ce06a"),
               ]
        for k in range(SROWS):
            add.append(label("sim line %d" % (k + 1), "Value", prm("Sim Row %d" % (k + 1)), rect(SLX + 8, SLY + SRH * k, SLW - 12 - SBW, SRH), 26.0, "ffffffff"))
        add.append(xypad("sim touch", "ResetOnGestureEnd/" + prm("SL X"), "ResetOnGestureEnd/" + prm("SL Y"), "tk_none.png", rect(SLX, SLY, SLW - SBW, SRH * SROWS)))
        for k in range(SPROWS):
            add.append(label("src line %d" % (k + 1), "Value", prm("Src Row %d" % (k + 1)), rect(SPX + 8, SPY + SPRH * k, SPW - 12, SPRH), 23.0, "ffffffff"))
        add.append(xypad("src touch", "ResetOnGestureEnd/" + prm("SR X"), "ResetOnGestureEnd/" + prm("SR Y"), "tk_none.png", rect(SPX, SPY, SPW, SPRH * SPROWS)))
        set_(t, "qlinkBoundsData", [])   # the Q-Link rows are scattered on this page: no rectangle rather than a wrong one
        # under the buttons and knobs: the list and texts must not cover them, so they go first
        for e in reversed(P(add)):
            comps.insert(0, e)
        # 0.46.1: the data wheel. A control takes the focus when it is touched (or by the cursor keys); in 0.45 / 0.46 the
        # list's focus frame lay UNDER the touch surface, so it never got the focus. Now a scroll strip at the right of
        # the list, on top of everything: touch it (or drag on it) and the wheel scrolls the list. The small Sim Browse
        # knob takes the focus again too.
        sbr = rect(SLX + SLW - SBW, SLY, SBW, SRH * SROWS)
        comps.append(P(image("sim bar", "0", sbr, "tk_simbar.png")))
        comps.append(P({"version": 2, "componentData": {"version": 1, "name": "Sim List", "type": "knobList", "data": {"version": 1, "handleName": "Data"}},
                        "handle remapping": {"version": 1, "map": [{"key": "Data", "value": prm("Sim Browse")}]},
                        "bounds": {"version": 1, "acceptsHWFocus": "Yes", "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                                   "boundsType": "Absolute", "bounds": sbr}}))
        for e in comps:
            if get(get(e, "componentData"), "name") == "Sim Browse":
                set_(get(e, "bounds"), "acceptsHWFocus", "Yes")
        done.append("SIMILAR page")
    # knobSim = knobUni whose Enter (data-wheel push) toggles Sim Enter (load the line)
    defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
    if not any(get(d, "key") == "knobList" for d in defs):   # 0.45: only the focus frame, as large as the list
        uni = next(d for d in defs if get(d, "key") == "knobUniS")
        kl = copy.deepcopy(uni); set_(kl, "key", "knobList")
        v = get(kl, "value")
        for a in get(v, "actions"):
            if get(a, "onAction") == "Enter Pressed":
                set_(a, "handler", "Toggle Switch"); set_(a, "handleName", prm("Sim Enter")); set_(a, "additionalData", "")
        # 0.46: the focus frame, and an invisible Knob: the data wheel turns the Knob of the focused control (0.45 had
        # only the frame: the wheel did nothing)
        keep = [e for e in get(v, "componentsData") if get(get(e, "componentData"), "name") in ("focus", "knob")]
        for e in keep:   # 0.46.1: the frame and an invisible knob over the whole strip (a drag on it scrolls too)
            set_(get(e, "bounds"), "bounds", "0 0 %d %d" % (SBW, SRH * SROWS))
            if get(get(e, "componentData"), "name") == "knob":
                set_(get(get(e, "componentData"), "data"), "filmStrip", "tk_none_fs.png")
        set_(v, "componentsData", keep)
        defs.append(kl)
    if not any(get(d, "key") == "knobSim" for d in defs):
        uni = next(d for d in defs if get(d, "key") == "knobUniS")
        kb = copy.deepcopy(uni)
        set_(kb, "key", "knobSim")
        for a in get(get(kb, "value"), "actions"):
            if get(a, "onAction") == "Enter Pressed":
                set_(a, "handler", "Toggle Switch"); set_(a, "handleName", prm("Sim Enter")); set_(a, "additionalData", "")
        defs.append(kb)


DESKTOP_SCALE = 0.75   # 0.42.1: the touch pages at 960 x 471 in the desktop plugin window (22 px text -> 16.5 px)


DK_GW, DK_GH = 210, 64      # group buttons (PAD, FX, ...), design px
DK_SW, DK_SH = 156, 56      # page buttons of the open group
DK_TOP = DK_GH + 8 + DK_SH + 8   # the touch page starts here


def desktop_tab_art(out, w, h, name):
    """on: a lighter panel with an accent bar at the bottom; off: transparent but for a hairline (the caption, drawn
    before the button, shows through both)"""
    on = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(on)
    d.rounded_rectangle((2, 2, w - 3, h - 3), 10, fill=(255, 255, 255, 34))
    d.rectangle((14, h - 7, w - 15, h - 3), fill=(0x3a, 0x86, 0xf0, 255))
    on.save(os.path.join(out, name + "_on.png"))
    off = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(off).rectangle((14, h - 4, w - 15, h - 3), fill=(255, 255, 255, 40))
    off.save(os.path.join(out, name + "_off.png"))


def desktop_tabs(prefix, selector, labels, w, h, img, size):
    """captions, then over each a GuiButton of the radio group Local/<n>/<selector> (gui_builder.tabs())"""
    n = len(labels)
    out = []
    for i, lab in enumerate(labels):
        rect = "%d 0 %d %d" % (i * w, w, h)
        t = text_label("%s cap %d" % (prefix, i), lab, rect, size, "ffe6e6e6")
        data = get(get(t, "componentData"), "data")
        set_(get(data, "textStyle"), "justification", "horizontallyCentred verticallyCentred")
        set_(get(get(data, "textStyle"), "font"), "style", "SemiBold")
        out.append(t)
        out.append(entry("%s tab %d" % (prefix, i), "GuiButton",
                         {"version": 2, "onImage": img + "_on.png", "offImage": img + "_off.png", "buttonId": i,
                          "numButtonsInGroup": n, "handleName": "Local/%d/%s" % (n, selector),
                          "gestureBehaviour": "Instant"}, rect))
    return out


def shown_for(e, selector, n, i):
    b = get(e, "bounds")
    set_(b, "version", 2)
    b.append(("additionalInvalidatingHandles", ["IndexedEnabling/%d/%d/Local/%d/%s" % (i, n, n, selector)]))
    return e


def post050(tui, tabs, prm, done):
    """0.50: pad colours on the screen: a film strip on Pad Hue NN (no sound = dark grey) beside each pad, wherever pads
    are shown; on EDIT the pad's Color (a menu) on its colour, next to Cur Pad; on the pad / FX pages a tile before the
    pad's name"""
    import re
    def hue(name, k, r):   # k: 1..16, 0 = Cur Hue
        return P(strip(name, "tk_hue.png", len(HUES), prm("Pad Hue %02d" % k) if k else prm("Cur Hue"), r))
    route = re.compile(r"^(Out|Choke|Mono|Sample|Duck|Color) (\d\d)$")
    for t in tabs:
        name = get(t, "tabName")
        comps = get(get(t, "componentDefinition"), "componentsData")
        add, n0 = [], 0
        for i, e in enumerate(list(comps)):
            nm = get(get(e, "componentData"), "name")
            x, y, w, h = [int(v) for v in get(get(e, "bounds"), "bounds").split()]
            m = route.match(nm)
            if m and name in ("OUT", "CHOKE", "MONO", "SAMPLE", "DUCK", "COLOR"):
                add.append(hue("hue %s" % m.group(2), int(m.group(2)), rect(x + 4, y + h - 9, w - 8, 7)))   # inside the cell (Q-Link frames)
            elif name == "MUTE" and nm.startswith("name "):
                add.append(hue("hue %s" % nm[5:], int(nm[5:]), rect(x, y + 25, 230, 5)))
            elif name == "GEN" and nm.startswith("keep "):
                add.append(hue("hue %s" % nm[5:], int(nm[5:]), rect(x + 4, y + h - 7, w - 8, 5)))
            elif name == "BROWSE" and re.match(r"^pad \d+$", nm):
                add.append(hue("hue %s" % nm[4:], int(nm[4:]), rect(x, y + 40, GCW - 16, 6)))
            elif name == "MIXER" and nm.startswith("pad no "):
                k = int(nm[7:]) + 1
                comps.insert(comps.index(e), hue("hue %d" % k, k, rect(x + 2, y + 2, w - 4, h - 4)))   # under the number
                set_(get(get(get(e, "componentData"), "data"), "textStyle"), "colour", "ffffffff")
                n0 += 1
            elif nm == "inst":   # a tile, then the name
                add.append(hue("cur hue", 0, rect(x, y + 6, 30, h - 12)))
                set_(get(e, "bounds"), "bounds", "%d %d %d %d" % (x + 40, y, w - 40, h))
        if name == "EDIT":   # the Color menu on its colour, at the right of Cur Pad
            add.append(hue("cur hue", 0, rect(226, 58, 86, 50)))
            add.append(P(tiny_knob("edit color", "textMenuBig", prm("Color"), rect(231, 59, 76, 48))))
        if add or n0:
            comps.extend(add)
            done.append("%s colours" % name)


def write_desktop_gui(tui_path, out_path, done, scale=DESKTOP_SCALE, groups=None):
    """0.42.1: a desktop layout for the MPC software (docs/desktop-gui.md): ONE tab (several would be laid side by
    side), the six function-key groups as buttons along the top, the open group's pages as a second row, and under
    them the touch page itself. The lists go back to the menu overlay, which the desktop opens as a pop-up menu (our
    list overlays are touch-only: the desktop never opens the knob overlay). A layout drawn for the mouse comes with
    the cosmetic pass."""
    g = load_pairs(tui_path)
    pd = get(g, "pageData")
    defs = get(get(pd, "componentDefinitions"), "localComponentDefinitions")
    def walk(o):
        if isinstance(o, Pairs):
            for i, (k, v) in enumerate(o):
                if k == "additionalData" and isinstance(v, str) and (v.startswith("list ov ") or v.startswith("knob overlay")):
                    o[i] = (k, "menu overlay")
                else:
                    walk(v)
        elif isinstance(o, list):
            for x in o:
                walk(x)
    walk(defs)
    skins = os.path.dirname(out_path)
    desktop_tab_art(skins, DK_GW, DK_GH, "dk_group")
    desktop_tab_art(skins, DK_SW, DK_SH, "dk_page")
    tabs = get(pd, "tabs")
    by_group = {}
    for t in tabs:
        by_group.setdefault(get(t, "fnKeyIndex"), []).append(t)
    keys = sorted(by_group)
    names = groups or ["G%d" % k for k in keys]
    W, H = 1280, DK_TOP + 628
    root = desktop_tabs("group", "group", names, DK_GW, DK_GH, "dk_group", 30.0)
    for gi, k in enumerate(keys):
        pages = sorted(by_group[k], key=lambda t: get(t, "fnKeySubIndex"))
        sel = "page%d" % gi
        kids = desktop_tabs("g%d" % gi, sel, [get(t, "tabName") for t in pages], DK_SW, DK_SH, "dk_page", 26.0)
        for pi, t in enumerate(pages):
            cname = "page %d-%d %s" % (gi, pi, get(t, "tabName"))
            defs.append(P({"key": cname, "value": get(t, "componentDefinition")}))
            e = entry(cname, cname, {"version": 1, "handleName": "Data"}, "0 %d 1280 628" % (DK_SH + 8))
            kids.append(shown_for(e, sel, len(pages), pi))
        gname = "group %d %s" % (gi, names[gi])
        defs.append(P({"key": gname, "value": {"version": 2, "actions": [],
                                                "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "0", "image": ""},
                                                                   "unfocussed": {"version": 1, "colour": "0", "image": ""}},
                                                "componentsData": kids}}))
        e = entry(gname, gname, {"version": 1, "handleName": "Data"}, "0 %d 1280 %d" % (DK_GH + 8, H - DK_GH - 8))
        root.append(shown_for(e, "group", len(keys), gi))
    defs.append(P({"key": "MPCtakt desktop", "value": {"version": 2, "actions": [],
                                                       "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "ff141415", "image": ""},
                                                                          "unfocussed": {"version": 1, "colour": "ff141415", "image": ""}},
                                                       "componentsData": root}}))
    set_(pd, "tabs", [P({"version": 3, "tabName": "MPCtakt", "fnKeyIndex": 0, "fnKeySubIndex": 0, "qlinkBoundsData": [],
                         "componentName": "MPCtakt desktop", "initialSize": "0 0 %d %d" % (W, H), "scale": scale})])
    with open(out_path, "w", encoding="utf-8") as f:
        f.write(dump(g) + "\n")
    done.append("%s (desktop, %d groups, %d pages, %d x %d at %.2f)" % (os.path.basename(out_path), len(keys), len(tabs),
                                                                       W * scale, H * scale, scale))


def post055(tui, tabs, prm, done, sw_images=None):
    """0.55: MASTER FX: each slot shows only for the effects that have it (MFX Sel), with the effect's own name on the
    first three; FILTER / EQ: Level and Gain of Cur Pad at the right of the meter"""
    defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
    have = {get(d, "key") for d in defs}
    sel = prm("MFX Sel")
    def show_for(e, i):
        b = get(e, "bounds")
        set_(b, "version", 2)
        set_(b, "showWhenDataModelInvalid", "Hide")
        b.append(("additionalInvalidatingHandles", ["IndexedEnabling/%d/3/%s" % (i, sel)]))
        return e
    def named(kind, text):   # a copy of a knob definition whose name label is a fixed text
        key = "%s T %s" % (kind, text)
        if key not in have:
            d = copy.deepcopy(next(x for x in defs if get(x, "key") == kind))
            set_(d, "key", key)
            for c in get(get(d, "value"), "componentsData"):
                cd = get(c, "componentData"); data = get(cd, "data")
                if get(cd, "type") == "Label" and get(data, "type") == "Name":
                    set_(data, "type", "Text"); data.append(("text", text))
            defs.append(d); have.add(key)
        return key
    # per slot (view name): the name for each effect (None: the effect has no such setting; "": the view's own name)
    # per slot (view name): which effects have it (0.55.2: the knob's name comes from the plugin, named after the chosen
    # effect's setting, so no fixed texts any more)
    # 0.57: every effect packed to the left: only the 12th slot (FX LFO Pad for DELAY) is not used by all three; the
    # second switch is Ping Pong / Freeze / Flanger (one picture per effect, the same view)
    slots = {"FX Extra": (1, 0, 1)}   # 0.57.2: CHORUS: Mode, FX LFO Pad
    sw_words = {"Ping Pong": ("PING PONG", "FREEZE", "RICH")}
    for t in tabs:
        if get(t, "tabName") != "MASTER FX":
            continue
        comps = get(get(t, "componentDefinition"), "componentsData")
        out = []
        for e in comps:
            nm = get(get(e, "componentData"), "name")
            if nm in sw_words:   # 0.57: one switch per effect, each with its own words
                cd = get(e, "componentData"); data = get(cd, "data")
                off = get(data, "offImage")
                for i, word in enumerate(sw_words[nm]):
                    c = show_for(copy.deepcopy(e), i)
                    set_(get(c, "componentData"), "name", "%s %d" % (nm, i))
                    slug = "fx_" + word.lower().replace(" ", "_")
                    d2 = get(get(c, "componentData"), "data")
                    set_(d2, "offImage", "tk_sw_%s.png" % slug); set_(d2, "onImage", "tk_sw_%s_on.png" % slug)
                    if sw_images is not None and off in sw_images:
                        w, h = sw_images[off][3], sw_images[off][4]
                        cap = word.title()
                        sw_images["tk_sw_%s.png" % slug] = ("pill", cap, ("Off", "On"), w, h, 0); sw_images["tk_sw_%s_on.png" % slug] = ("pill", cap, ("Off", "On"), w, h, 1)
                    out.append(c)
                continue
            if nm not in slots:
                out.append(e); continue
            has = slots[nm]
            if all(has):
                out.append(e); continue
            for i, h in enumerate(has):
                if not h:
                    continue
                c = show_for(copy.deepcopy(e), i)
                set_(get(c, "componentData"), "name", "%s %d" % (nm, i))
                out.append(c)
        set_(get(t, "componentDefinition"), "componentsData", out)
        done.append("MASTER FX slots")
    for t in tabs:   # 0.55: Level and Gain beside the meter (they take the focus: the data wheel sets them)
        name = get(t, "tabName")
        if name not in ("FILTER", "EQ"):
            continue
        y0 = 26 if name == "FILTER" else 38
        comps = get(get(t, "componentDefinition"), "componentsData")
        comps.append(text_label("cur level t", "LEVEL", rect(1160, y0 - 4, 116, 24), 18.0, "ff9a9aa0"))
        comps.append(tiny_knob("cur level", "knobTinyUni", prm("Level"), rect(1178, y0 + 18, 76, 78)))
        comps.append(text_label("cur gain t", "GAIN", rect(1160, y0 + 98, 116, 24), 18.0, "ff9a9aa0"))
        comps.append(tiny_knob("cur gain", "knobMixBi", prm("Gain"), rect(1178, y0 + 120, 76, 78)))
        done.append("%s Level / Gain" % name)


def post039(tui, tabs, prm, done):
    """0.39: twins in one slot, the sidechain pages' extras, meters, GEN info, lists"""
    def comps_of(t):
        return get(get(t, "componentDefinition"), "componentsData")
    def find(t, name):
        for e in comps_of(t):
            if get(get(e, "componentData"), "name") == name:
                return e
        return None
    def bounds(e):
        return get(get(e, "bounds"), "bounds")
    # 0.40: twins no longer share a slot (on the MPC the hidden one on top seemed to take the touches: Speed "did not
    # work" in Free); each has its own slot and only one of the two shows
    twins = {}
    for t in tabs:
        name = get(t, "tabName")
        comps = comps_of(t)
        for b, a in twins.get(name, []):   # b drawn where a is (each shown for one value of its switch)
            eb, ea = find(t, b), find(t, a)
            if eb is None or ea is None:
                sys.exit("post039: %s / %s not on %s" % (a, b, name))
            set_(get(eb, "bounds"), "bounds", bounds(ea))
            done.append("%s twin" % b)
        if name in ("SC A", "SC B", "SIDECHAIN"):
            g = "" if name == "SIDECHAIN" else name[-1]   # 0.54: the SIDECHAIN page's views are "SC Len Sync" ...
            if name == "SIDECHAIN":   # 0.57: one length knob (ms or a note value, the plugin says which): no extra knob
                comps.extend(P([label("sc max", "Value", prm("SC Max"), rect(23, 38, 160, 30), 22.0, "ffbdbdbd"),
                                label("sc min", "Value", prm("SC Min"), rect(23, 104, 160, 30), 22.0, "ffbdbdbd")]))
                done.append("SIDECHAIN +Min/Max")
                continue
            ls = find(t, "SC%s Len Sync" % g)
            ln = copy.deepcopy(ls)   # Length (ms): a small knob at the right of the curve, shown when Len Mode = ms
            set_(get(ln, "componentData"), "name", "SC%s Length" % g)
            set_(get(ln, "componentData"), "type", "knobUniS")
            set_(get(ln, "bounds"), "bounds", "1096 122 172 66")
            if find(t, "SC%s Length" % g) is not None:
                sys.exit("post039: SC%s Length already on the page" % g)
            m = get(get(ln, "handle remapping"), "map")
            set_(m[0], "value", prm("SC%s Length" % g))
            inv = get(get(ln, "bounds"), "additionalInvalidatingHandles")
            inv[0] = inv[0].replace("IndexedEnabling/1/", "IndexedEnabling/0/")
            comps.append(ln)
            add = [label("sc max", "Value", prm("SC%s Max" % g), rect(23, 38, 160, 30), 22.0, "ffbdbdbd"),
                   label("sc min", "Value", prm("SC%s Min" % g), rect(23, 104, 160, 30), 22.0, "ffbdbdbd")]
            comps.extend(P(add))
            done.append("%s +Length +Min/Max" % name)
        if name in ("WAVE", "FILTER", "EQ"):   # level of Cur Pad
            r = {"WAVE": rect(1100, 84, 14, MX_METER_H), "FILTER": rect(1130, 26, 14, MX_METER_H), "EQ": rect(1130, 38, 14, MX_METER_H)}[name]
            comps.extend(P([strip("cur meter", "tk_meter.png", METER_FRAMES, prm("Meter Cur"), r)]))
            done.append("%s meter" % name)
    # 0.40: lists. The MPC's own MenuOverlay comes up empty and cannot be left (0.38). A list of 2..40 choices opens a
    # list overlay of ours: the knob overlay (it works and closes) + a picture of every choice + a marker that follows
    # the value (a film strip on the handle). Longer lists open the knob overlay alone.
    defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
    dmap = {get(d, "key"): d for d in defs}
    reps = {get(e, "key"): get(e, "value") for e in get(get(tui, "pageData"), "replacementStrings")}
    def opens_menu(d):
        try:
            acts = get(get(d, "value"), "actions")
        except KeyError:
            return False
        for a in acts:
            if get(a, "handler") == "Show Overlay" and get(a, "additionalData") == "menu overlay":
                return True
        return False
    menu_types = {k for k, d in dmap.items() if opens_menu(d)}
    lists = {}
    nlist = 0
    for t in tabs:
        for e in comps_of(t):
            cd = get(e, "componentData")
            ty = get(cd, "type")
            if ty not in menu_types:
                continue
            try:
                m = get(get(e, "handle remapping"), "map")
            except KeyError:
                continue
            h = next((get(x, "value") for x in m if get(x, "key") == "Data"), None)
            vals = reps.get(h)
            if not vals or not (2 <= len(vals) <= LIST_MAX):
                continue
            key = tuple(vals)
            if key not in lists:
                li = len(lists)
                lists[key] = li
                ov = copy.deepcopy(dmap["knob overlay"])
                set_(ov, "key", "list ov %d" % li)
                n_, (lx, ly, lw, lh), _rowh = list_geometry(len(vals))
                kids = get(get(ov, "value"), "componentsData")
                kids.append(P({"version": 2, "componentData": {"version": 1, "name": "list", "type": "Image",
                               "data": {"version": 2, "imageType": "Regular", "colour": "0", "image": "tk_list_%d.png" % li}},
                               "handle remapping": {"version": 1, "map": []},
                               "bounds": {"version": 1, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                                          "boundsType": "Absolute", "bounds": "%d %d %d %d" % (lx, ly, lw, lh)}}))
                kids.append(P({"version": 2, "componentData": {"version": 1, "name": "marker", "type": "Image",
                               "data": {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": "tk_listm_%d.png" % li,
                                        "numFrames": len(vals), "handleName": "Data"}},
                               "handle remapping": {"version": 1, "map": []},
                               "bounds": {"version": 1, "acceptsHWFocus": "No", "showWhenDataModelInvalid": "Show", "whenVisible": "Always",
                                          "boundsType": "Absolute", "bounds": "%d %d %d %d" % (lx - LIST_MW - 4, ly, LIST_MW, lh)}}))
                defs.append(ov); dmap["list ov %d" % li] = ov
                LIST_IMAGES.append((li, list(vals)))
            li = lists[key]
            nt = "%s L%d" % (ty, li)
            if nt not in dmap:
                d = copy.deepcopy(dmap[ty])
                set_(d, "key", nt)
                for a in get(get(d, "value"), "actions"):
                    if get(a, "handler") == "Show Overlay" and get(a, "additionalData") == "menu overlay":
                        set_(a, "additionalData", "list ov %d" % li)
                defs.append(d); dmap[nt] = d
            set_(cd, "type", nt)
            nlist += 1
    done.append("lists: %d controls, %d list overlays" % (nlist, len(lists)))
    n = [0]
    def walk(o):
        if isinstance(o, Pairs):
            for i, (k, v) in enumerate(o):
                if k == "additionalData" and v == "menu overlay":
                    o[i] = (k, "knob overlay"); n[0] += 1
                else:
                    walk(v)
        elif isinstance(o, list):
            for x in o:
                walk(x)
    walk(tui)
    done.append("lists -> knob overlay x%d" % n[0])


def fix_qlinks(path, tabs, prm):
    """the MIXER's knobs on the 16 levels (0.32)"""
    q = load_pairs(path)
    m = get(get(q, "Screen Mode Q-Links"), "map")
    names = [get(t, "tabName") for t in tabs]
    for i, e in enumerate(m):
        # SubTab stays as the SDK writes it (from 1). 0.38 (from 0) gave each sub-tab the Q-Links of the next one, and
        # STRETCH none: the MPC counts from 1. 0.37's failure came from a project that kept older assignments.
        if i < len(names) and names[i] == "MIXER":
            ql = get(e, "Q-Links")
            order = [13, 14, 15, 16, 9, 10, 11, 12, 5, 6, 7, 8, 1, 2, 3, 4]   # RowTopDown: bank 1 = pads 1..4
            val = {"Q-Link %d" % n: int(prm("Level %02d" % (k + 1)).split()[1]) for k, n in enumerate(order)}
            for j, (key, _v) in enumerate(ql):
                ql[j] = (key, val[key])
    with open(path, "w", encoding="utf-8") as f:
        f.write(dump(q) + "\n")


# ---- 0.55.2: the Q-Link rules, applied last, on the written TUI.json and Q-Links.json -------------------------------
# 1. a page's banks are its rows of Q-Link controls, from bank 1, and each bank's rectangle encloses its controls;
# 2. touching any of them selects its bank (switches too: wrapped in a component whose touch selects the bank and flips
#    the value; a bare Button widget takes the touch and selects nothing);
# 3. a discrete parameter has discrete steps (replacementStrings: choices, bools, small integers);
# 5. no action buttons (LOAD, SAVE KIT, BPM /2, ...) on the Q-Links: a turn would trigger them;
# 7. Program Mode Q-Links: the 16 most used settings of Cur Pad.
PROGRAM_QLINKS = {13: "Level", 14: "Pan", 15: "Pitch", 16: "Gain", 9: "Cutoff", 10: "Reso", 11: "Drive", 12: "F Type",
                  5: "Attack", 6: "Decay", 7: "Sus Level", 8: "Release", 1: "Start", 2: "End", 3: "Dly Send", 4: "Rev Send"}


def qlinks055(tmp, prm, params, push_names, done):
    tui_path, q_path = os.path.join(tmp, "TUI.json"), os.path.join(tmp, "Q-Links.json")
    tui, q = load_pairs(tui_path), load_pairs(q_path)
    kinds = {i: (p.get("kind"), len(p.get("choices") or [])) for i, p in enumerate(params)}
    pushes = set()
    for n in push_names:
        try:
            pushes.add(int(prm(n).split()[1]))
        except KeyError:
            pass
    tabs = []
    def find_tabs(o):
        if isinstance(o, Pairs):
            keys = [k for k, _ in o]
            if "tabName" in keys and "fnKeyIndex" in keys:
                tabs.append(o)
            for _, v in o:
                find_tabs(v)
        elif isinstance(o, list):
            for v in o:
                find_tabs(v)
    find_tabs(tui)
    bytab = {(get(t, "fnKeyIndex") + 1, get(t, "fnKeySubIndex") + 1): t for t in tabs}
    defs = get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions")
    have = {get(d, "key") for d in defs}
    reps = get(get(tui, "pageData"), "replacementStrings")
    repkeys = {get(e, "key") for e in reps}
    wrapped = removed = 0
    for m in get(get(q, "Screen Mode Q-Links"), "map"):
        t = bytab.get((get(m, "Tab"), get(m, "SubTab")))
        if t is None or get(m, "Bank Direction") != "RowTopDown":
            continue
        ql = get(m, "Q-Links")
        val = {k: v for k, v in ql}
        if get(t, "tabName") != "GEN":   # rule 5 (GEN keeps what it has: the types)
            for k in list(val):
                if val[k] in pushes:
                    val[k] = -1; removed += 1
        banks = [[val["Q-Link %d" % n] for n in bank] for bank in BANKS_ROWTOPDOWN]
        filled = [b for b in banks if any(v >= 0 for v in b)]
        for bi, bank in enumerate(BANKS_ROWTOPDOWN):   # rule 1
            src = filled[bi] if bi < len(filled) else [-1, -1, -1, -1]
            for n, v in zip(bank, src):
                val["Q-Link %d" % n] = v
        for i, (key, _v) in enumerate(ql):
            ql[i] = (key, val[key])
        comps = get(get(t, "componentDefinition"), "componentsData")
        qvals = {v for v in val.values() if v >= 0}
        for c in comps:   # 0.57: rule 2 for the MIXER's faders: a bare Slider selects nothing; wrapped, a touch selects its bank
            cd = get(c, "componentData")
            if get(cd, "type") != "Slider":
                continue
            data = get(cd, "data")
            h = get(data, "handleName")
            if not (isinstance(h, str) and h.startswith("Parameter ")) or int(h.split()[1]) not in qvals:
                continue
            w, hh = list(map(int, get(get(c, "bounds"), "bounds").split()))[2:]
            key = "qslider %s %dx%d" % (get(data, "thumbImage"), w, hh)
            if key not in have:
                child = copy.deepcopy(c)
                set_(get(child, "componentData"), "name", "slider")
                set_(get(get(child, "componentData"), "data"), "handleName", "Data")
                set_(get(child, "bounds"), "bounds", rect(0, 0, w, hh))
                defs.append(P({"key": key, "value": {
                    "version": 2,
                    "actions": [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""}],
                    "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "00000000", "image": ""},
                                       "unfocussed": {"version": 1, "colour": "00000000", "image": ""}},
                    "ignoreMousePresses": False, "disableCoarseDataWheel": False,
                    "componentsData": []}}))
                get(get(defs[-1], "value"), "componentsData").append(child)
                have.add(key)
            set_(cd, "type", key)
            set_(cd, "data", P({"version": 1, "handleName": "Data"}))
            set_(get(c, "handle remapping"), "map", [P({"key": "Data", "value": h})])
            wrapped += 1
        where = {}
        for c in comps:
            try:
                mp = get(get(c, "handle remapping"), "map")
            except KeyError:
                continue
            for mm in mp:
                v = get(mm, "value")
                if isinstance(v, str) and v.startswith("Parameter ") and get(mm, "key") == "Data":
                    where.setdefault(int(v.split()[1]), []).append(c)
        old = [list(map(int, r.split())) for r in get(t, "qlinkBoundsData")]
        def inside(r, b):
            for v in b:
                for c in where.get(v, [])[:1]:
                    x, y, w_, h_ = map(int, get(get(c, "bounds"), "bounds").split())
                    if not (r[0] <= x + w_ / 2 <= r[0] + r[2] and r[1] <= y + h_ / 2 <= r[1] + r[3]):
                        return False
            return True
        keep = len(old) == len(filled) and all(inside(r, b) for r, b in zip(old, filled))   # the page's own, when right
        if old and not keep:   # rule 1: one rectangle per bank, around its controls
            rects = []
            for b in filled:
                xs = []
                for v in b:
                    for c in where.get(v, [])[:1]:
                        xs.append(list(map(int, get(get(c, "bounds"), "bounds").split())))
                if not xs:
                    continue
                x0 = max(0, min(r[0] for r in xs) - 6); y0 = max(0, min(r[1] for r in xs) - 6)
                x1 = min(1280, max(r[0] + r[2] for r in xs) + 6); y1 = min(628, max(r[1] + r[3] for r in xs) + 6)
                rects.append([x0, y0, x1, y1])
            for a_, b_ in zip(rects, rects[1:]):   # neighbours meet half-way instead of overlapping
                if a_[3] > b_[1] and a_[1] < b_[1] and a_[0] < b_[2] and b_[0] < a_[2]:
                    mid = (a_[3] + b_[1]) // 2; a_[3] = mid; b_[1] = mid
            set_(t, "qlinkBoundsData", ["%d %d %d %d" % (r[0], r[1], r[2] - r[0], r[3] - r[1]) for r in rects])
        if get(t, "tabName") == "LFO":   # 0.57: the first bank's frame starts under the LFO 1 / 2 / 3 selectors (44 high)
            rs = [list(map(int, r.split())) for r in get(t, "qlinkBoundsData")]
            if rs and rs[0][1] < SEL_H + 1:
                rs[0][3] -= SEL_H + 1 - rs[0][1]; rs[0][1] = SEL_H + 1
                set_(t, "qlinkBoundsData", ["%d %d %d %d" % tuple(r) for r in rs])
        for v in [v for b in filled for v in b if v >= 0]:
            kind, nch = kinds.get(v, ("float", 0))
            key = "Parameter %d" % v
            if kind in ("choice", "bool") and key not in repkeys and nch:   # rule 3
                reps.append(P({"key": key, "value": list(params[v]["choices"])})); repkeys.add(key)
            for c in where.get(v, []):   # rule 2: a bare two-state switch becomes a component that selects the bank
                cd = get(c, "componentData")
                if get(cd, "type") != "Button":
                    continue
                data = get(cd, "data")
                try:
                    if get(data, "numButtonsInGroup") != 1 or get(data, "buttonId") != 1:
                        continue
                    on, off = get(data, "onImage"), get(data, "offImage")
                except KeyError:
                    continue
                if (kind == "choice" and nch != 2) or kind not in ("choice", "bool"):
                    continue
                w, h = list(map(int, get(get(c, "bounds"), "bounds").split()))[2:]
                strip_img = "tk_qs_%s" % off.replace("tk_", "")
                key = "qswitch %s %dx%d" % (off, w, h)
                if key not in have:
                    defs.append(P({"key": key, "value": {
                        "version": 2,
                        "actions": [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""},
                                    {"version": 1, "onAction": "Mouse Down", "handler": "Toggle Switch", "handleName": "Data", "additionalData": ""}],
                        "backgroundData": {"version": 1, "focussed": {"version": 1, "colour": "00000000", "image": ""},
                                           "unfocussed": {"version": 1, "colour": "00000000", "image": ""}},
                        "ignoreMousePresses": False, "disableCoarseDataWheel": False,
                        "componentsData": [strip("state", strip_img, 2, "Data", rect(0, 0, w, h))]}}))
                    have.add(key)
                    a, b = Image.open(os.path.join(tmp, off)).convert("RGBA"), Image.open(os.path.join(tmp, on)).convert("RGBA")
                    im = Image.new("RGBA", (a.width, a.height * 2), (0, 0, 0, 0)); im.paste(a, (0, 0)); im.paste(b.resize(a.size), (0, a.height))
                    im.save(os.path.join(tmp, strip_img))
                set_(cd, "type", key)
                set_(cd, "data", P({"version": 1, "handleName": "Data"}))
                wrapped += 1
    prog = get(q, "Program Mode Q-Links")   # rule 7
    for i, (k, _v) in enumerate(prog):
        n = int(k.split()[-1])
        try:
            prog[i] = (k, int(prm(PROGRAM_QLINKS[n]).split()[1]))
        except (KeyError, ValueError):
            pass
    with open(tui_path, "w", encoding="utf-8") as f:
        f.write(dump(tui) + "\n")
    with open(q_path, "w", encoding="utf-8") as f:
        f.write(dump(q) + "\n")
    done.append("Q-Links: %d action buttons off, %d switches select their bank" % (removed, wrapped))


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
            if name in ("WAVE", "AMP ENV"):
                comps = get(get(t, "componentDefinition"), "componentsData")
                add = page_wave(prm) if name == "WAVE" else page_env(prm)
                comps.extend(P(add))
                done.append("%s +%d" % (name, len(add)))
        if len(done) != 2:
            sys.exit("ui.json needs pages named WAVE and AMP ENV")
        # KITS: the name of the selected kit, big, under the knobs (a Value label: its text comes from the plugin)
        for t in tabs:
            if get(t, "tabName") == "KITS":
                comps = get(get(t, "componentDefinition"), "componentsData")
                comps.append(P(label("kit name", "Value", prm("Kit Name"), rect(40, 372, 1200, 64), 36.0, "ffffffff")))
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
            if get(t, "tabName") in ("FILTER", "EQ", "LFO 1", "LFO 2", "LFO 3", "LFO"):   # 0.30 / 0.31: pad name, pictures, live values
                comps = get(get(t, "componentDefinition"), "componentsData")
                add = page_fx(prm, get(t, "tabName"))
                comps.extend(P(add))
                done.append("%s +%d" % (get(t, "tabName"), len(add)))
            if get(t, "tabName") == "MIDI":
                comps = get(get(t, "componentDefinition"), "componentsData")
                comps.append(P(label("learn info", "Value", prm("Learn Info"), rect(40, 318, 606, 44), 25.0, "ffffffff")))   # 0.46: + the last note
                comps.append(P(label("midi out", "Value", prm("MIDI Out St"), rect(650, 318, 590, 44), 22.0, "ff4ce06a")))   # 0.36
                comps.append(P(image("cc table", "0", rect(40, 366, 1200, 250), "tk_cctable.png")))
                done.append("MIDI +2")
        # 0.28: action buttons are plain push buttons: an image Button (no switch look) whose handle is wrapped in
        # ResetOnGestureEnd (back to off when the finger lifts); the plugin acts on the press (see PushBtn in
        # MPCtakt.cpp). 0.29: red while the finger is down (gestureBehaviour Hold), grey again when it lifts.
        pre041(tui, tabs, prm, done, params)
        pre044(tui, tabs, prm, done)
        push_names = ("Load Kit", "Save Kit", "MIDI Learn", "Clear Learn", "Up", "Open", "Load", "Fav", "Clear", "Rename Kit", "Rename Bank", "Save Kit As", "Guess BPM",
                      "New Kit", "Generate", "Gen Similar", "Gen Random", "BPM /2", "BPM x2") + tuple(SIM_BTN)
        push = {prm(n): n for n in push_names}
        buttons = {"tk_btn_zoom_off.png": ("Zoom Off", 142, 34, False), "tk_btn_zoom_off_on.png": ("Zoom Off", 142, 34, True)}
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
                        img = "tk_btn_%s.png" % push[v].lower().replace(" ", "_").replace("/", "half")
                        imgp = img.replace(".png", "_on.png")
                        txt = SIM_BTN.get(push[v], {"Gen Similar": "Similar", "Gen Random": "Random", "Save Kit As": "Save As", "BPM /2": "BPM /2", "BPM x2": "BPM *2"}.get(push[v], push[v]))
                        buttons[img] = (txt, min(w - 24, 190), min(h - 20, 58), False)
                        buttons[imgp] = (txt, min(w - 24, 190), min(h - 20, 58), True)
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
        name_chars = " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_."   # = kNameChars in MPCtakt.cpp
        for name, values in (("Kit Prog", ["%03d" % k for k in range(1, 129)]), ("Kit Bank", ["%03d" % k for k in range(128)]),
                             ("Browse", ["<  >"] * 128), ("Sim Browse", ["<  >"] * 128), ("Name Pos", [str(k) for k in range(1, 25)]),
                             ("Name Chr", ["(space)" if ch == " " else ch for ch in name_chars]),
                             # 0.53.5: the sidechains' whole numbers, one step per click (they showed plain numbers anyway)
                             # 0.54: Pad, Out Ch, Out CC start with Off
                             ("SC Pad", ["Off"] + [str(k) for k in range(1, 17)]), ("SC Out Ch", ["Off"] + [str(k) for k in range(1, 17)]),
                             ("SC Out CC", ["Off"] + [str(k) for k in range(0, 120)]),
                             ("SC Min", [str(k) for k in range(0, 128)]), ("SC Max", [str(k) for k in range(0, 128)]),
                             ("LFO Sel", ["LFO 1", "LFO 2", "LFO 3"]), ("SC Sel", ["A", "B"]), ("MFX Sel", ["Delay", "Reverb", "Chorus"])) + \
                            tuple(json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "steps.json"))).items()):   # 0.55.2: whole numbers on Q-Links
            key = prm(name)
            if not any(get(e, "key") == key for e in reps):
                reps.append(P({"key": key, "value": values}))
        post032(tui, tabs, prm, done)
        sw_images = post033(tui, tabs, prm, {pp["index"]: pp for pp in params}, done)
        post034(tui, tabs, prm, done)
        mixer_defs(get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions"))   # 0.45 (needs post033/034's defs)
        post041(tui, tabs, prm, done)
        post050(tui, tabs, prm, done)   # before post039: it makes the list overlay of EDIT's Color
        post039(tui, tabs, prm, done)
        post044(tui, tabs, prm, done)
        post055(tui, tabs, prm, done, sw_images)
        add_rings(tui, tabs, prm, done)
        bigger_labels(tui, done)
        with open(tui_path, "w", encoding="utf-8") as f:
            f.write(dump(tui) + "\n")
        # plugin window at 0.75; Program Edit panel at 0.57 (its height is fixed at about 359 px)
        # plugin window at 0.75 (960 x 567 on screen); Program Edit panel scaled to its fixed height of about 359 px
        grp = ["PAD", "FX", "BROWSE", "MIX", "ROUTE", "SETUP"]
        write_desktop_gui(tui_path, os.path.join(os.path.dirname(tui_path), "GUI-Popout.json"), done, groups=grp)
        write_desktop_gui(tui_path, os.path.join(os.path.dirname(tui_path), "GUI-ProgramEdit.json"), done,
                          round(359.0 / (DK_TOP + 628), 3), groups=grp)
        make_small_knobs(tmp)
        make_tiny_knobs(tmp)
        for img, spec in sw_images.items():
            switch_png(tmp, img, spec)
        make_pngs(tmp)
        make_fx_pngs(tmp)
        make_xruler(tmp)
        make_038_pngs(tmp)
        list_pngs(tmp)
        keep_pngs(tmp)
        pngs054(tmp)
        sim_pngs(tmp)
        for img, (text, w, h, on) in buttons.items():
            button_png(tmp, img, text.upper(), w, h, on)
        fill_qlinks(os.path.join(tmp, "Q-Links.json"), tui, idx)
        fix_qlinks(os.path.join(tmp, "Q-Links.json"), tabs, prm)
        qlinks055(tmp, prm, params, push_names, done)
        skins = os.path.join(project, "skins")
        if os.path.isdir(skins):
            shutil.rmtree(skins)
        shutil.copytree(tmp, skins)
        print("skins/ written: " + ", ".join(done))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
