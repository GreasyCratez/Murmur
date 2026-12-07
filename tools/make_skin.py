#!/usr/bin/env python3
"""Murmur and Murmur FX skins: writes Plugin Skins (TUI.json, Q-Links.json, PNGs) for either plugin, plus previews.

Look, "night murmuration": deep ink to aubergine, quiet panels with a fine hairline, satin graphite knobs whose value
is a thin aurora arc (teal, periwinkle, violet, rose), pale lavender lettering. Colour is kept for what moves: the
waveform, the arcs, the cloud orb and the lit keys. Nothing else shouts.

Rules every page follows (the same as the rest of the GreasyCratez family, all learned on the hardware):
  * knobs on the Q-Links sit in rows of four, one bank per row (RowTopDown); the MPC frames the live bank, so no
    other control may sit inside a frame (checked here, with overlaps and page bounds);
  * keys are touch-only Buttons on parameters; choice lists are knobs or rows of keys (the MenuOverlay is blank on
    MPC OS 3.10.1.12 for third-party plugins, so it is never used);
  * everything that never changes (labels, value pills, frames, hints, art) is painted into the page background;
  * the waveform is a row of film-strip columns the plugin writes; displays that are film strips (orb, LFO scope)
    are shielded, so nothing is changed by an accidental touch;
  * the touch surface is made of XY pads, the one live widget proven on the MPC for touch (TouchEQ's band points).
    0.3.0: a touch strip where the waveform pad was (the instrument's real waveform stays inside it; the effect's
    drawn history is gone) and the cloud pad (Spray across, Density up) framed like the strip so it reads as a touch
    control too. 0.3.1 took the ribbon under the strip and the Steer / Bow keys out (they did not work on the MPC).
    The strip has two pads: one on Position itself (shown while Strip To = Position)
    and one on Strip (every other target). Pads that bend a target have a twin with ResetOnGestureEnd for the Spring
    setting; the plugin's show / hide switches pick which is shown (IndexedEnabling / RangedEnabling, also proven).
    Markers (display-only XY pads under a shield) show where the cloud reads;
  * what the strip goes to is picked from the chip over it: a drawn pick-list (Open List = 1, a
    dimming layer, one radio Button per target, a Done key), the house way, since the native MenuOverlay is blank.

Usage:  make_skin.py murmur|fx <build/params.json> <out skins dir> [--preview <dir>] [--wave <wav for the preview>]
"""
import argparse
import json
import math
import os
import random
import re
import shutil
import struct
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
SDK = os.environ.get("MPC_SDK") or os.path.join(HERE, "..", "..", "..")
sys.path.insert(0, os.path.join(SDK, "tools"))
from gen_ui import (Obj, obj, dump_json, entry, component_definition, action, knob_filmstrip_data,  # noqa: E402
                    button_data, knob_overlay_data, overlay_component)

FONT_SEMI = os.path.join(HERE, "fonts", "BarlowSemiCondensed-SemiBold.ttf")
FONT_MED = os.path.join(HERE, "fonts", "BarlowSemiCondensed-Medium.ttf")
FONT_LOGO = os.path.join(HERE, "fonts", "Montserrat-VF.ttf")
FONT_NAME = "Titillium Web"          # the MPC's own font for live text
W, HT, SS = 1280, 628, 4

# ---------------------------------------------------------------------------------------------------- palette
INK_TOP, INK_BOT = (13, 11, 26), (27, 20, 48)
PANEL = (30, 23, 54)
PILL = (18, 14, 34)
TEXT = (233, 227, 255)               # values, captions on keys
LABEL = (190, 182, 226)              # knob names
MUTED = (140, 131, 186)              # section titles, hints
FAINT = (96, 88, 140)
AURORA = [(0.0, (91, 231, 196)), (0.36, (142, 155, 255)), (0.68, (176, 124, 255)), (1.0, (255, 148, 184))]

# ---------------------------------------------------------------------------------------------------- geometry
K = 64                     # knob image
CW = 116                   # knob cell width (touch area)
CELL_H = K + 50
PITCH = 140                # knob to knob in a row of four
WAVE_COLS, WAVE_LEVELS = 160, 24
COLW = 5                   # one waveform column (160 x 5 = 800)
WAVE_H = 184               # the touch strip's track (the instrument's waveform lives inside it)
RAIL_H, RAIL_FRAMES = 18, 101
KC = 56                    # compact knob: the Q-Link rows under the touch surface
HERO_Y1 = 292              # the hero band ends here
WX, WY = 262, 58           # the touch strip (and the instrument's waveform in it)
WW = COLW * WAVE_COLS
HEAD_Y = 37                # the header line over the strip and the cloud pad
PAD_X, PAD_W = 1082, 176   # the cloud pad: the same top and height as the strip
ORB_C = (PAD_X + PAD_W // 2, WY + WAVE_H // 2)
PUCK = 64                  # the TOUCH page map's flock
ORB = 132
CHIP_W = 196               # a target chip (opens its pick-list)
STRIP_LIGHT = (30, 76)     # the strip's light under the finger
TD_POSITION = 13           # mm::kTdPosition: the last touch destination (Strip To = Position plays the knob itself)
ORB_FRAMES, HALO_FRAMES = 48, 24
SCOPE = (232, 72)
BROWSE_LINES = 7


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def aur(t):
    t = max(0.0, min(1.0, t))
    for (t0, c0), (t1, c1) in zip(AURORA, AURORA[1:]):
        if t <= t1:
            return mix(c0, c1, (t - t0) / (t1 - t0))
    return AURORA[-1][1]


def rgba(c, a=255):
    return tuple(c) + (int(a),)


def argb(c, a=255):
    return "%02x%02x%02x%02x" % (a, c[0], c[1], c[2])


def font(path, size):
    return ImageFont.truetype(path, size)


_LF = {}


def logo_font(size, weight):
    key = (size, weight)
    if key not in _LF:
        f = ImageFont.truetype(FONT_LOGO, size)
        try:
            f.set_variation_by_axes([weight])
        except Exception:
            pass
        _LF[key] = f
    return _LF[key]


# ---------------------------------------------------------------------------------------------------- lettering
_TEXT = {}


def ink_text(s, size, fill, path=FONT_SEMI, track=0.0):
    """Text drawn 4x and scaled down; track = extra letter spacing in px."""
    key = (s, size, tuple(fill), path, track)
    if key not in _TEXT:
        f = font(path, size * SS)
        asc, desc = f.getmetrics()
        if track:
            widths = [f.getlength(ch) for ch in s]
            w = int(sum(widths) + track * SS * max(0, len(s) - 1)) + 4 * SS
        else:
            l, _, r, _ = f.getbbox(s)
            w = r - l + 4 * SS
        h = asc + desc + 2 * SS
        m = Image.new("L", (max(1, w), h), 0)
        d = ImageDraw.Draw(m)
        if track:
            x = 2 * SS
            for ch, cw_ in zip(s, widths):
                d.text((x, SS), ch, font=f, fill=255)
                x += cw_ + track * SS
        else:
            l = f.getbbox(s)[0]
            d.text((2 * SS - l, SS), s, font=f, fill=255)
        m = m.resize((max(1, w // SS), max(1, h // SS)), Image.LANCZOS)
        g = Image.new("RGBA", m.size, tuple(fill) + (0,))
        g.putalpha(m)
        _TEXT[key] = g
    return _TEXT[key]


def put(im, g, xy, anchor="mm"):
    x, y = xy
    w, h = g.size
    x -= {"l": 0, "m": w / 2.0, "r": w}[anchor[0]]
    y -= {"t": 0, "m": h / 2.0, "b": h}[anchor[1]]
    im.alpha_composite(g, (int(round(x)), int(round(y))))


def label(im, xy, s, size=16, fill=LABEL, anchor="mm", path=FONT_SEMI, track=0.0):
    put(im, ink_text(s, size, fill, path, track), xy, anchor)


def caps(im, xy, s, size=13, fill=MUTED, anchor="lm"):
    label(im, xy, s.upper(), size, fill, anchor, FONT_SEMI, track=1.6)


class Blend:
    """ImageDraw that blends: on an RGBA image ImageDraw replaces pixels (a translucent line becomes a hole or a solid
    stroke), so every call draws on a clear layer that is then composited."""
    def __init__(self, im):
        self.im = im

    def __getattr__(self, name):
        def call(*a, **k):
            lay = Image.new("RGBA", self.im.size, (0, 0, 0, 0))
            getattr(ImageDraw.Draw(lay), name)(*a, **k)
            self.im.alpha_composite(lay)
        return call


def layer():
    return Image.new("RGBA", (W, HT), (0, 0, 0, 0))


def rounded(w, h, radius, fill, outline=None, ow=1, alpha=255):
    big = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    d.rounded_rectangle([0, 0, w * SS - 1, h * SS - 1], radius=radius * SS, fill=rgba(fill, alpha),
                        outline=outline, width=ow * SS if outline else 0)
    return big.resize((w, h), Image.LANCZOS)


def glow(im, shape_fn, radius, size=None):
    """Composites a blurred copy of what shape_fn draws (onto a fresh RGBA layer) under the image."""
    g = Image.new("RGBA", size or im.size, (0, 0, 0, 0))
    shape_fn(ImageDraw.Draw(g))
    return Image.alpha_composite(im, g.filter(ImageFilter.GaussianBlur(radius)))


# ---------------------------------------------------------------------------------------------------- parameters
class Params:
    def __init__(self, path):
        with open(path, encoding="utf-8") as f:
            d = json.load(f)
        self.name, self.vendor = d["name"], d["vendor"]
        self.list = d["params"]
        self.idx = {p["name"]: p["index"] for p in self.list}

    def __getitem__(self, name):
        if name not in self.idx:
            sys.exit('make_skin: the plugin has no parameter "%s"' % name)
        return self.list[self.idx[name]]

    def H(self, name):
        return "Parameter %d" % self[name]["index"]


PR = None     # the Params of the plugin being drawn

BIPOLAR = {"Scan", "Pitch", "Tune A", "Tune B", "Tilt", "Key Pos", "Fine", "Filter Env", "Strip Depth"} | {"Mod %d Amt" % i for i in range(1, 7)}
ENC_NAMES = {"Sample A", "Sample B", "Root Key", "Bend Range"}


def is_enc(name):
    return name in ENC_NAMES or PR[name]["kind"] == "choice"


# ---------------------------------------------------------------------------------------------------- layout
class Lay:
    def __init__(self, pg):
        self.pg = pg
        self.w = []          # controls and live text
        self.d = []          # painted decoration, in order
        self.q = {n for _, ids in pg["groups"] for n in ids}

    def section(self, x0, y0, x1, y1, title=None, hint=None):
        self.d.append(("section", x0, y0, x1, y1, title, hint))

    def art(self, kind, *a):
        self.d.append((kind,) + a)

    def knob(self, name, cx, cy, text=None, value=True, cw=CW, size=K):
        big = size >= K
        self.w.append(dict(kind="knob", param=name, cx=cx, cy=cy, size=size, value=value, enc=is_enc(name), cw=cw,
                           bip=name in BIPOLAR, label=text if text is not None else name, qlink=name in self.q,
                           ch=size + (50 if big else 48), lab=size + (11 if big else 10), pill=size + (22 if big else 20)))

    def row(self, names, cy, x0, labels=None, pitch=PITCH, cw=CW, size=K):
        for c, n in enumerate(names):
            self.knob(n, x0 + c * pitch, cy, labels[c] if labels else None, cw=cw, size=size)

    def key(self, name, x, y, w, h, text, idx=None, big=False):
        p = PR[name]
        n = len(p["choices"]) if (idx is not None and p["choices"]) else (2 if idx is not None else 1)
        self.w.append(dict(kind="key", param=name, x=x, y=y, w=w, h=h, label=text, idx=1 if idx is None else idx,
                           n=1 if idx is None else n, big=big))

    def keys(self, name, x, y, w, h, gap=8, labels=None):
        ch = PR[name]["choices"] or ["Off", "On"]
        for i, c in enumerate(ch):
            self.key(name, x + i * (w + gap), y, w, h, labels[i] if labels else c, idx=i)

    def text(self, name, x, y, w, h, size, just="left verticallyCentred", colour=TEXT, conds=(), excl=None):
        self.w.append(dict(kind="text", param=name, x=x, y=y, w=w, h=h, size=size, just=just, colour=colour,
                           conds=list(conds), excl=excl))

    def chip(self, name, k, x, y, w, h):
        """A target chip: shows the choice of `name`; touching it sets Open List to k (its pick-list)."""
        self.w.append(dict(kind="chip", param=name, k=k, x=x, y=y, w=w, h=h))

    def wave(self, x, y):
        self.w.append(dict(kind="wave", param="Wave 001", x=x, y=y, w=COLW * WAVE_COLS, h=WAVE_H))

    def rail(self, name, x, y, w, drag_y0, drag_h):
        """Position rail: a film strip that follows the parameter, and over the waveform a clear layer that drags it."""
        self.w.append(dict(kind="rail", param=name, x=x, y=y, w=w, h=RAIL_H))
        self.w.append(dict(kind="drag", param=name, x=x, y=drag_y0, w=w, h=drag_h))

    def orb(self, cx, cy, dens, spray):
        self.w.append(dict(kind="orb", param=dens, halo=spray, x=cx - ORB // 2, y=cy - ORB // 2, w=ORB, h=ORB))

    def scope(self, name, x, y):
        self.w.append(dict(kind="scope", param=name, x=x, y=y, w=SCOPE[0], h=SCOPE[1]))

    def pad(self, xparam, yparam, x, y, w, h, puck, on=None, spring=None, axis="y", conds=(), excl=None):
        """A live XY pad. on: the show / hide switch; spring: the switch that picks the ResetOnGestureEnd twin;
        conds: more (param, idx or (lo, hi)) that must hold for it to show; excl: pads of one excl never show together."""
        self.w.append(dict(kind="pad", param=xparam, yparam=yparam, x=x, y=y, w=w, h=h, puck=puck, on=on, spring=spring,
                           axis=axis, conds=list(conds), excl=excl))

    def mark(self, xparam, x, y, w, h, img, conds=()):
        """A display-only XY pad (x follows the parameter, y is Mid = 0.5): a marker over the waveform."""
        self.w.append(dict(kind="mark", param=xparam, x=x, y=y, w=w, h=h, img=img, conds=list(conds)))

    def shield(self, x, y, w, h):
        self.w.append(dict(kind="shield", param=None, x=x, y=y, w=w, h=h))

    def cover(self, param, idx, x, y, w, h, img, conds=None):
        """A picture shown while the switch param is at idx (a hidden zone), or while all conds hold."""
        self.w.append(dict(kind="cover", param=param, idx=idx, x=x, y=y, w=w, h=h, img=img,
                           conds=list(conds) if conds else [(param, idx)]))

    def bline(self, k, x, y, w, h):
        self.w.append(dict(kind="bline", param="Line %d" % k, pick="Pick %d" % k, x=x, y=y, w=w, h=h,
                           mid=k == (BROWSE_LINES + 1) // 2))


def bounds(wd):
    if wd["kind"] == "knob":
        return wd["cx"] - wd["cw"] // 2, wd["cy"] - wd["size"] // 2, wd["cw"], wd["ch"]
    return wd["x"], wd["y"], wd["w"], wd["h"]


TOUCH = ("knob", "key", "drag", "bline", "shield", "pad", "chip")


def cond(name, idx):
    """IndexedEnabling: valid while the switch / choice parameter `name` is at idx; idx (lo, hi): RangedEnabling."""
    p = PR[name]
    n = len(p["choices"]) if p["choices"] else 2
    if isinstance(idx, tuple):
        return "RangedEnabling/%d/%d/%d/%s" % (idx[0], idx[1], n, PR.H(name))
    return "IndexedEnabling/%d/%d/%s" % (idx, n, PR.H(name))


def cond_holds(name, idx, value=None):
    """For the previews: does (name, idx) hold at the parameter's default (or at `value`, a step index)?"""
    p = PR[name]
    n = len(p["choices"]) if p["choices"] else 2
    cur = value if value is not None else int(round(p["default"] * (n - 1)))
    return idx[0] <= cur <= idx[1] if isinstance(idx, tuple) else cur == idx


# ---------------------------------------------------------------------------------------------------- shared pieces
def row4(L, x0, y0, x1, names, cy_off=86, labels=None, cw=CW, pitch=PITCH, size=K):
    span = (len(names) - 1) * pitch
    cx0 = (x0 + x1) // 2 - span // 2
    L.row(names, y0 + cy_off, cx0, labels, pitch, cw, size)


# the compact Q-Link rows under the hero: two bands of two panels
CROWS = [(300, 456), (464, 620)]


def crow(L, band, side, title, names, labels=None, hint=None):
    y0, y1 = CROWS[band]
    x0, x1 = (10, 634) if side == 0 else (646, 1270)
    L.section(x0, y0, x1, y1, title, hint)
    row4(L, x0, y0, x1, names, cy_off=70, labels=labels, size=KC)


def hero(L, which, logo, tagline):
    """The top band: wordmark and keys; the touch strip (the instrument's waveform and markers inside it) with its
    target chip and live value; the cloud pad, framed like the strip."""
    L.section(10, 8, 1270, HERO_Y1)
    L.art("logo", 34, 52, logo)
    L.art("tagline", 36, 86, tagline)
    pos = ("Strip To", TD_POSITION)
    bend = ("Strip To", (0, TD_POSITION - 1))
    # the strip: header (title, target chip, live value), the track
    L.art("head", WX + 30, HEAD_Y, "Touch strip")
    L.chip("Strip To", 1, WX + 160, HEAD_Y - 16, CHIP_W, 32)
    L.text("Position", WX + WW - 330, HEAD_Y - 12, 330, 24, 17, "right verticallyCentred", LABEL, conds=[pos], excl="sv")
    L.text("Strip", WX + WW - 330, HEAD_Y - 12, 330, 24, 17, "right verticallyCentred", LABEL, conds=[bend], excl="sv")
    L.art("strip", WX, WY, WW, WAVE_H, which == "wave")
    if which == "wave":
        L.wave(WX, WY)
    # the ends of the strip say what they mean: Position (the effect: now ... 10 s ago), or a bend (- / +)
    if which != "wave":
        L.cover("Strip To", TD_POSITION, WX, WY, WW, WAVE_H, "ends_pos.png", conds=[pos])
    L.cover("Strip To", 0, WX, WY, WW, WAVE_H, "ends_bend.png", conds=[bend])
    L.cover("Touch Strip", 0, WX, WY, WW, WAVE_H, "strip_off.png")
    # where the cloud reads: the window's edges, the beam, the second cloud (display only, under a shield). The
    # effect has no markers: they need the plugin to notify the host from a thread of its own, which it does not have.
    if which == "wave":
        lm = ("Live Markers", 1)
        L.mark("Win Lo", WX, WY, WW, WAVE_H, "mk_lo.png", [lm])
        L.mark("Win Hi", WX, WY, WW, WAVE_H, "mk_hi.png", [lm])
        L.mark("Now 2", WX, WY, WW, WAVE_H, "mk_now2.png", [lm, ("Strip To", 3)])
        L.mark("Now", WX, WY, WW, WAVE_H, "mk_now.png", [lm])
    L.shield(WX - 10, WY - 6, WW + 20, WAVE_H + 12)
    # two pads, one shown at a time: on Position itself (absolute, the knob follows), or on Strip (a bend, springs)
    L.pad("Position", "Ribbon Y", WX, WY, WW, WAVE_H, "puck_strip.png", on="Touch Strip", axis="x", conds=[pos], excl="strip")
    L.pad("Strip", "Ribbon Y", WX, WY, WW, WAVE_H, "puck_strip.png", on="Touch Strip", spring="Strip Spring", axis="x",
          conds=[bend], excl="strip")
    if which == "wave":
        L.text("Status", WX, WY + WAVE_H + 12, WW, 24, 17, "horizontallyCentred verticallyCentred", MUTED)
    else:
        L.art("hint_c", WX + WW // 2, WY + WAVE_H + 24, "pick what the strip plays;  on Position, Freeze it and drag to scratch the past")
    # the cloud pad: Density up, Spray across, framed like the strip
    L.art("head", PAD_X + 2, HEAD_Y, "Cloud pad")
    L.art("cloudpad", PAD_X, WY, PAD_W, WAVE_H)
    L.orb(ORB_C[0], ORB_C[1], "Density", "Spray")
    L.cover("Cloud Pad", 0, PAD_X, WY, PAD_W, WAVE_H, "pad_off.png")
    L.pad("Spray", "Density", PAD_X, WY, PAD_W, WAVE_H, "puck_orb.png", on="Cloud Pad")


# ---------------------------------------------------------------------------------------------------- Murmur pages
def m_hero(L, second):
    hero(L, "wave", "murmur", "granular cloud")
    L.art("caption", 36, 114, "Edit source")
    L.keys("Edit Source", 36, 124, 52, 32, labels=["A", "B"])
    L.art("caption", 36, 180, "Density" if second == "Sync" else "Samples")
    L.key(second, 100, 166, 112, 30, "Tempo Sync" if second == "Sync" else "Rescan")
    L.art("caption", 36, 214, "Touch")
    L.key("Touch Play", 36, 226, 176, 32, "Touch Play")


def m_cloud(L):
    m_hero(L, "Sync")
    crow(L, 0, 0, "Cloud", ["Position", "Size", "Density", "Spray"], hint="where, how long, how many, how scattered")
    crow(L, 0, 1, "Pitch", ["Pitch", "Pitch Spray", "Spray Scale", "Reverse"], ["Pitch", "Pitch Spray", "Scale", "Reverse"],
         hint="spray snaps to the scale")
    crow(L, 1, 0, "Motion", ["Scan", "Time Jitter", "Pan Spray", "Gain Spray"], ["Scan", "Jitter", "Pan Spray", "Gain Spray"])
    crow(L, 1, 1, "Voice", ["Blend", "Attack", "Release", "Level"], ["A / B Blend", "Attack", "Release", "Level"])


def m_source(L):
    m_hero(L, "Rescan")
    crow(L, 0, 0, "Samples", ["Sample A", "Tune A", "Sample B", "Tune B"], hint="turn to pick, LOAD to browse")
    crow(L, 0, 1, "Blend + Split", ["Blend", "Root Key", "Split Lo", "Split Hi"], ["A / B Blend", "Root Key", "Split Lo", "Split Hi"],
         hint="the three layers part here")
    crow(L, 1, 0, "Layers", ["Low", "Body", "Air", "Layer Spray"], hint="Low, Body and Air of every grain")
    L.section(646, 464, 1270, 620, "Where samples come from")
    L.art("note_s", 670, 506, ["1 - 16 built in, made for Murmur;  then every WAV in  Murmur Samples",
                               "LOAD finds a WAV anywhere and copies it there",
                               "up to 20 s, mono or stereo, any rate",
                               "projects remember the file by name"])


def m_touch(L, fx=False):
    L.section(10, 8, 1270, 300, "Touch surface", "each zone can be hidden;  the Strip records as automation")
    L.art("touchmap", 34, 48, fx)
    L.text("Strip To", 196, 246, 150, 24, 18, "left verticallyCentred", TEXT)
    L.art("caption", 806, 60, "Show")
    if fx:
        L.key("Touch Strip", 806, 72, 215, 40, "Strip")
        L.key("Cloud Pad", 1031, 72, 215, 40, "Cloud Pad")
        L.art("caption", 806, 140, "Freeze")
        L.key("Freeze", 806, 152, 440, 52, "Freeze", big=True)
        L.art("note_s", 806, 230, ["Freeze holds the last ten seconds; with the strip",
                                   "on Position, drag through them like a record."])
    else:
        L.key("Touch Strip", 806, 72, 140, 40, "Strip")
        L.key("Cloud Pad", 956, 72, 140, 40, "Cloud")
        L.key("Live Markers", 1106, 72, 140, 40, "Markers")
        L.art("caption", 806, 140, "Play from the screen")
        L.key("Touch Play", 806, 152, 440, 52, "Touch Play", big=True)
        L.art("note_s", 806, 230, ["A held note at the Root Key: the screen alone plays.",
                                   "Turn it off again to play from the pads."])
    L.section(10, 308, 634, 620, "Touch strip", "Position plays the knob;  the rest bend around theirs")
    L.art("caption", 36, 370, "Snap")
    L.keys("Pitch Snap", 82, 352, 104, 36, labels=["Off", "Semitones", "Scale"])
    L.key("Strip Spring", 452, 352, 156, 36, "Springs Back")
    L.art("hint", 36, 424, "Snap steps Pitch;  Flock Lag glides the cloud after you.")
    row4(L, 10, 308, 634, ["Strip To", "Strip Depth", "Flock Lag", "Spray Scale"], cy_off=196,
         labels=["Goes To", "Depth", "Flock Lag", "Snap Scale"])
    L.section(646, 308, 1270, 620, "Cloud pad", "beside the strip")
    L.art("note_s", 672, 380, ["Drag across: Spray, how scattered the grains are.",
                               "Drag up: Density, how many grains there are.",
                               "The two knobs follow your finger, and stay where you",
                               "leave them. Hide the pad with Show above."])


def m_load(L):
    L.section(10, 8, 840, 620, "Browse", "touch a line to move there, the lit line to open or load")
    for k in range(1, BROWSE_LINES + 1):
        L.bline(k, 34, 54 + (k - 1) * 66, 782, 54)
    L.text("Path", 34, 520, 782, 30, 17, "left verticallyCentred", MUTED)
    L.key("Back", 34, 562, 120, 40, "Back")
    L.key("Rescan", 166, 562, 120, 40, "Rescan")
    L.section(852, 8, 1270, 620, "Load into")
    L.keys("Edit Source", 880, 56, 170, 44, gap=10, labels=["Sample A", "Sample B"])
    row4(L, 852, 120, 1270, ["Browse"], labels=["Scroll"], cy_off=60)
    L.text("Status", 872, 330, 378, 30, 17, "horizontallyCentred verticallyCentred", MUTED)
    L.art("note", 876, 404, ["Folders first, then WAV files.",
                             "A file from outside the sample",
                             "folders is copied into",
                             "Murmur Samples, so the project",
                             "finds it again next time."])


def m_shape(L):
    L.section(10, 8, 634, 310, "Grain window", "how each grain fades in and out")
    L.art("windows", 322, 92)
    row4(L, 10, 8, 634, ["Sides", "Tilt", "Curve", "Size"], cy_off=196)
    L.section(646, 8, 1270, 310, "Amp envelope", "per note, over the whole cloud")
    L.art("adsr", 958, 92)
    row4(L, 646, 8, 1270, ["Attack", "Decay", "Sustain", "Release"], cy_off=196)
    L.section(10, 318, 634, 620, "Voice")
    L.keys("Voice Mode", 52, 362, 124, 38, gap=12)
    row4(L, 10, 318, 634, ["Glide", "Bend Range", "Velocity", "Key Track"], cy_off=196)
    L.section(646, 318, 1270, 620, "Keys + output", "Key Pos: the key moves the cloud")
    L.art("keyboard", 958, 392)
    row4(L, 646, 318, 1270, ["Key Pos", "Fine", "Pitch", "Level"], cy_off=196)


def lfo_band(L, y0, n):
    L.section(10, y0, 1270, y0 + 200, "LFO %d" % n)
    L.scope("LFO %d Shape" % n, 34, y0 + 46)
    L.key("LFO %d Sync" % n, 34, y0 + 140, 124, 36, "Tempo Sync")
    L.key("LFO %d Retrig" % n, 168, y0 + 140, 124, 36, "Retrigger")
    L.row(["LFO %d Rate" % n, "LFO %d Shape" % n, "LFO %d Fade" % n, "LFO %d Phase" % n], y0 + 92, 560, ["Rate", "Shape", "Fade In", "Phase"], pitch=170)


def m_lfo(L):
    lfo_band(L, 8, 1)
    lfo_band(L, 214, 2)
    L.section(10, 420, 1270, 620, "Mod envelope", "a source for the matrix")
    L.art("adsr_small", 150, 514)
    L.row(["Mod Attack", "Mod Decay", "Mod Sustain", "Mod Release"], 512, 560, ["Attack", "Decay", "Sustain", "Release"], pitch=170)


def m_matrix(L):
    L.section(10, 8, 1270, 620, "Mod matrix", "six routes: a source moves a destination by the amount (+ or -)")
    xs = [230 + 190 * i for i in range(6)]
    for i, x in enumerate(xs):
        L.art("slot", x, 66, str(i + 1))
        L.knob("Mod %d Src" % (i + 1), x, 156, "", cw=170)
        L.art("arrow", x, 264)
        L.knob("Mod %d Dest" % (i + 1), x, 328, "", cw=170)
        L.art("arrow", x, 436)
        L.knob("Mod %d Amt" % (i + 1), x, 500, "", cw=170)
    L.art("rowcap", 30, 182, "From")
    L.art("rowcap", 30, 354, "To")
    L.art("rowcap", 30, 526, "Amount")


def m_fx(L):
    L.section(10, 8, 634, 310, "Filter", "after the cloud, before the space")
    L.keys("Filter Type", 46, 52, 128, 36, gap=12, labels=["Off", "Low Pass", "Band Pass", "High Pass"][:1] + ["Low Pass", "Band Pass", "High Pass"])
    row4(L, 10, 8, 634, ["Cutoff", "Resonance", "Filter Env", "Filter Key"], cy_off=196)
    L.section(646, 8, 1270, 310, "Width", "Drift: a slow, wide chorus")
    L.art("stereo", 958, 92)
    row4(L, 646, 8, 1270, ["Drift", "Width", "Pre-Delay"], cy_off=196)
    L.section(10, 318, 634, 620, "Delay")
    L.key("Delay Sync", 46, 362, 128, 36, "Tempo Sync")
    L.key("Ping Pong", 186, 362, 128, 36, "Ping Pong")
    L.art("echoes_small", 470, 380)
    row4(L, 10, 318, 634, ["Delay Time", "Delay Fdbk", "Delay Tone", "Delay Mix"], cy_off=196, labels=["Time", "Feedback", "Tone", "Mix"])
    L.section(646, 318, 1270, 620, "Reverb", "a dark, wide room")
    L.art("room", 958, 400)
    row4(L, 646, 318, 1270, ["Room Size", "Reverb Decay", "Damping", "Reverb Mix"], cy_off=196, labels=["Size", "Decay", "Damping", "Mix"])


MURMUR_PAGES = [
    dict(key="CLOUD", tab="CLOUD", lay=m_cloud, groups=[("Cloud", ["Position", "Size", "Density", "Spray"]),
                                                       ("Pitch", ["Pitch", "Pitch Spray", "Spray Scale", "Reverse"]),
                                                       ("Motion", ["Scan", "Time Jitter", "Pan Spray", "Gain Spray"]),
                                                       ("Voice", ["Blend", "Attack", "Release", "Level"])]),
    dict(key="CLOUD", tab="TOUCH", lay=m_touch, groups=[("Strip", ["Strip To", "Strip Depth", "Flock Lag", "Spray Scale"])]),
    dict(key="SOURCE", tab="SOURCE", lay=m_source, groups=[("Samples", ["Sample A", "Tune A", "Sample B", "Tune B"]),
                                                          ("Blend", ["Blend", "Root Key", "Split Lo", "Split Hi"]),
                                                          ("Layers", ["Low", "Body", "Air", "Layer Spray"])]),
    dict(key="SOURCE", tab="LOAD", lay=m_load, groups=[("Browse", ["Browse"])]),
    dict(key="SHAPE", tab="SHAPE", lay=m_shape, groups=[("Window", ["Sides", "Tilt", "Curve", "Size"]),
                                                       ("Amp", ["Attack", "Decay", "Sustain", "Release"]),
                                                       ("Voice", ["Glide", "Bend Range", "Velocity", "Key Track"]),
                                                       ("Keys", ["Key Pos", "Fine", "Pitch", "Level"])]),
    dict(key="MOD", tab="LFO", lay=m_lfo, groups=[("LFO 1", ["LFO 1 Rate", "LFO 1 Shape", "LFO 1 Fade", "LFO 1 Phase"]),
                                                 ("LFO 2", ["LFO 2 Rate", "LFO 2 Shape", "LFO 2 Fade", "LFO 2 Phase"]),
                                                 ("Env", ["Mod Attack", "Mod Decay", "Mod Sustain", "Mod Release"])]),
    dict(key="MOD", tab="MATRIX", lay=m_matrix, groups=[("Src", ["Mod %d Src" % i for i in range(1, 5)]),
                                                       ("Dest", ["Mod %d Dest" % i for i in range(1, 5)]),
                                                       ("Amt", ["Mod %d Amt" % i for i in range(1, 5)]),
                                                       ("Amt 5-6", ["Mod 5 Amt", "Mod 6 Amt"])]),
    dict(key="FX", tab="FX", lay=m_fx, groups=[("Filter", ["Cutoff", "Resonance", "Filter Env", "Filter Key"]),
                                              ("Width", ["Drift", "Width", "Pre-Delay"]),
                                              ("Delay", ["Delay Time", "Delay Fdbk", "Delay Tone", "Delay Mix"]),
                                              ("Reverb", ["Room Size", "Reverb Decay", "Damping", "Reverb Mix"])]),
]
MURMUR_PROGRAM_QLINKS = ["Position", "Size", "Density", "Spray", "Pitch", "Pitch Spray", "Scan", "Reverse", "Blend", "Layer Spray",
                         "Cutoff", "Drift", "Delay Mix", "Reverb Mix", "Attack", "Release"]


# ---------------------------------------------------------------------------------------------------- Murmur FX pages
def f_grains(L):
    hero(L, "history", "murmur", "live granular fx")
    L.key("Freeze", 36, 110, 210, 46, "Freeze", big=True)
    L.key("Sync", 36, 166, 102, 30, "Sync")
    L.key("Kill Dry", 144, 166, 102, 30, "Kill Dry")
    crow(L, 0, 0, "Cloud", ["Position", "Size", "Density", "Spray"], hint="how far back, how long, how many, how scattered")
    crow(L, 0, 1, "Pitch", ["Pitch", "Pitch Spray", "Spray Scale", "Reverse"], ["Pitch", "Pitch Spray", "Scale", "Reverse"],
         hint="spray snaps to the scale")
    crow(L, 1, 0, "Motion", ["Scan", "Time Jitter", "Pan Spray", "Gain Spray"], ["Scan", "Jitter", "Pan Spray", "Gain Spray"],
         hint="Scan moves through a frozen history")
    crow(L, 1, 1, "Mix", ["Mix", "Feedback", "Duck", "Level"])


def f_touch(L):
    m_touch(L, fx=True)


def f_shape(L):
    L.section(10, 8, 1270, 310, "Grain window", "how each grain fades in and out")
    L.art("windows", 262, 140)
    L.row(["Sides", "Tilt", "Curve", "Size"], 160, 590, pitch=170)
    L.section(10, 318, 1270, 620, "Tone", "a filter and a slow wide chorus on the cloud")
    L.keys("Filter Type", 40, 362, 112, 36, gap=10, labels=["Off", "Low Pass", "Band Pass", "High Pass"])
    L.art("stereo", 250, 490)
    L.row(["Cutoff", "Resonance", "Drift", "Width"], 470, 590, pitch=170)


def f_space(L):
    L.section(10, 8, 1270, 310, "Delay", "echoes of the cloud only")
    L.key("Delay Sync", 40, 56, 128, 36, "Tempo Sync")
    L.key("Ping Pong", 180, 56, 128, 36, "Ping Pong")
    L.art("echoes_small", 250, 196)
    L.row(["Delay Time", "Delay Fdbk", "Delay Tone", "Delay Mix"], 160, 590, ["Time", "Feedback", "Tone", "Mix"], pitch=170)
    L.section(10, 318, 1270, 620, "Reverb", "a dark, wide room")
    L.art("room", 230, 470)
    L.row(["Room Size", "Reverb Decay", "Damping", "Reverb Mix"], 470, 470, ["Size", "Decay", "Damping", "Mix"], pitch=150)
    L.knob("Pre-Delay", 1150, 470)


FX_PAGES = [
    dict(key="GRAINS", tab="GRAINS", lay=f_grains, groups=[("Cloud", ["Position", "Size", "Density", "Spray"]),
                                                          ("Pitch", ["Pitch", "Pitch Spray", "Spray Scale", "Reverse"]),
                                                          ("Motion", ["Scan", "Time Jitter", "Pan Spray", "Gain Spray"]),
                                                          ("Mix", ["Mix", "Feedback", "Duck", "Level"])]),
    dict(key="GRAINS", tab="TOUCH", lay=f_touch, groups=[("Strip", ["Strip To", "Strip Depth", "Flock Lag", "Spray Scale"])]),
    dict(key="SHAPE", tab="SHAPE", lay=f_shape, groups=[("Window", ["Sides", "Tilt", "Curve", "Size"]),
                                                       ("Tone", ["Cutoff", "Resonance", "Drift", "Width"])]),
    dict(key="SPACE", tab="SPACE", lay=f_space, groups=[("Delay", ["Delay Time", "Delay Fdbk", "Delay Tone", "Delay Mix"]),
                                                       ("Reverb", ["Room Size", "Reverb Decay", "Damping", "Reverb Mix"]),
                                                       ("Pre", ["Pre-Delay"])]),
]
FX_PROGRAM_QLINKS = ["Mix", "Position", "Size", "Density", "Spray", "Pitch", "Pitch Spray", "Feedback", "Scan", "Reverse",
                     "Time Jitter", "Cutoff", "Drift", "Delay Mix", "Reverb Mix", "Level"]


def page_layout(pg):
    """Lay a page out; return (Lay, Q-Link rectangles). Checks the layout rules."""
    L = Lay(pg)
    pg["lay"](L)
    touch = [wd for wd in L.w if wd["kind"] in TOUCH]
    rects = []
    for gname, ids in pg["groups"]:
        cells = []
        for pid in ids:
            hit = [wd for wd in L.w if wd["kind"] == "knob" and wd["param"] == pid and wd["qlink"]]
            assert len(hit) == 1, "%s: %s is not placed exactly once as a Q-Link knob" % (pg["tab"], pid)
            cells.append(hit[0])
        assert len({c["cy"] for c in cells}) == 1, "%s: group %s is not in line" % (pg["tab"], gname)
        order = [bounds(c)[0] for c in cells]
        assert order == sorted(order), "%s: group %s is out of order" % (pg["tab"], gname)
        bs = [bounds(c) for c in cells]
        x0, y0 = min(b[0] for b in bs) - 5, min(b[1] for b in bs) - 12
        x1, y1 = max(b[0] + b[2] for b in bs) + 5, max(b[1] + b[3] for b in bs) + 5
        rects.append((x0, y0, x1 - x0, y1 - y0))
        for wd in L.w:
            if wd in cells or wd["kind"] in ("drag",):
                continue
            bx, by, bw, bh = bounds(wd)
            assert bx >= x1 or bx + bw <= x0 or by >= y1 or by + bh <= y0, \
                "%s: the %s frame cuts %s %s" % (pg["tab"], gname, wd["kind"], wd["param"])
    allw = [wd for wd in L.w if wd["kind"] in ("knob", "key", "bline", "text", "drag", "pad", "chip")]
    for i, a in enumerate(allw):
        ax, ay, aw, ah = bounds(a)
        assert ax >= 0 and ay >= 0 and ax + aw <= W and ay + ah <= HT, "%s: %s %s is off the page" % (pg["tab"], a["kind"], a["param"])
        for b in allw[i + 1:]:
            if a.get("excl") and a.get("excl") == b.get("excl"):
                continue                      # shown one at a time (conditions that exclude each other)
            bx, by, bw, bh = bounds(b)
            assert ax >= bx + bw or bx >= ax + aw or ay >= by + bh or by >= ay + ah, \
                "%s: %s %s overlaps %s %s" % (pg["tab"], a["kind"], a["param"], b["kind"], b["param"])
    return L, ["%d %d %d %d" % r for r in rects]


# ---------------------------------------------------------------------------------------------------- images: knobs
_KB = {}


def knob_body(size):
    """Satin graphite: a soft drop shadow, a dark body lit from the upper left, a faint rim."""
    if size in _KB:
        return _KB[size]
    big = size * SS
    c = big / 2.0
    R = big * 0.335
    im = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    sh = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    ImageDraw.Draw(sh).ellipse([c - R, c - R + big * 0.05, c + R, c + R + big * 0.05], fill=(0, 0, 0, 170))
    im = Image.alpha_composite(im, sh.filter(ImageFilter.GaussianBlur(big * 0.04)))
    body = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(body)
    n = 48
    for i in range(n):
        t = i / (n - 1.0)
        r = R * (1.0 - 0.82 * t)
        ox, oy = -R * 0.30 * t, -R * 0.36 * t
        d.ellipse([c + ox - r, c + oy - r, c + ox + r, c + oy + r], fill=rgba(mix((22, 18, 34), (66, 58, 92), t ** 1.6)))
    m = Image.new("L", (big, big), 0)
    ImageDraw.Draw(m).ellipse([c - R, c - R, c + R, c + R], fill=255)
    im.paste(body, (0, 0), m)
    rim = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    rd = ImageDraw.Draw(rim)
    rd.ellipse([c - R, c - R, c + R, c + R], outline=(0, 0, 0, 200), width=int(SS * 1.2))
    rd.arc([c - R + SS, c - R + SS, c + R - SS, c + R - SS], 190, 300, fill=(255, 255, 255, 46), width=int(SS * 1.1))
    im = Image.alpha_composite(im, rim)
    _KB[size] = (im, R)
    return _KB[size]


def knob_strip(size, mode, frames=128):
    """mode: 'uni' (arc from the left end), 'bip' (arc from the top), 'enc' (a dot on the ring, steps)."""
    big = size * SS
    c = big / 2.0
    base, R = knob_body(size)
    rt = big * 0.455                                  # value ring
    track = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    ImageDraw.Draw(track).arc([c - rt, c - rt, c + rt, c + rt], 120, 420, fill=(255, 255, 255, 26), width=int(SS * 2.2))
    under = Image.alpha_composite(track, base)
    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    for fi in range(frames):
        t = fi / (frames - 1.0)
        a = 120 + 300 * t
        im = under.copy()
        arc = Image.new("RGBA", (big, big), (0, 0, 0, 0))
        ad = ImageDraw.Draw(arc)
        if mode in ("uni", "bip"):
            a0, a1 = (120, a) if mode == "uni" else ((270, a) if a >= 270 else (a, 270))
            steps = max(1, int((a1 - a0) / 2.0))
            for s in range(steps):
                s0 = a0 + (a1 - a0) * s / steps
                s1 = a0 + (a1 - a0) * (s + 1) / steps
                col = aur((0.5 * (s0 + s1) - 120) / 300.0)
                ad.arc([c - rt, c - rt, c + rt, c + rt], s0, s1 + 0.6, fill=rgba(col), width=int(SS * 2.4))
        else:
            px_, py_ = c + math.cos(math.radians(a)) * rt, c + math.sin(math.radians(a)) * rt
            rr = SS * 2.6
            ad.ellipse([px_ - rr, py_ - rr, px_ + rr, py_ + rr], fill=rgba(aur(t)))
        g = arc.filter(ImageFilter.GaussianBlur(SS * 2.2))
        im = Image.alpha_composite(Image.alpha_composite(g, im), arc)
        # the pointer on the body
        d = ImageDraw.Draw(im)
        ca, sa = math.cos(math.radians(a)), math.sin(math.radians(a))
        if mode == "enc":
            px_, py_ = c + ca * R * 0.62, c + sa * R * 0.62
            rr = SS * 2.4
            d.ellipse([px_ - rr, py_ - rr, px_ + rr, py_ + rr], fill=rgba(TEXT))
        else:
            d.line([(c + ca * R * 0.30, c + sa * R * 0.30), (c + ca * R * 0.86, c + sa * R * 0.86)], fill=rgba(TEXT),
                   width=int(SS * 2.0))
        strip.paste(im.resize((size, size), Image.LANCZOS), (0, fi * size))
    return strip


# ---------------------------------------------------------------------------------------------------- images: keys
def key_img(w, h, on, big=False):
    """A lit key: a soft aurora wash and a bright edge over the painted key (off: nothing, the paint shows)."""
    if not on:
        return Image.new("RGBA", (w, h), (0, 0, 0, 0))
    bw, bh = w * SS, h * SS
    im = Image.new("RGBA", (bw, bh), (0, 0, 0, 0))
    grad = Image.new("RGBA", (bw, 1))
    for x in range(bw):
        grad.putpixel((x, 0), rgba(aur(0.05 + 0.7 * x / bw), 64 if not big else 80))
    grad = grad.resize((bw, bh))
    m = Image.new("L", (bw, bh), 0)
    r = bh // 2
    ImageDraw.Draw(m).rounded_rectangle([SS, SS, bw - SS - 1, bh - SS - 1], radius=r, fill=255)
    im.paste(grad, (0, 0), m)
    edge = Image.new("RGBA", (bw, bh), (0, 0, 0, 0))
    ed = ImageDraw.Draw(edge)
    ed.rounded_rectangle([SS, SS, bw - SS - 1, bh - SS - 1], radius=r, outline=rgba(aur(0.25), 230), width=int(SS * 1.5))
    dx, dy, dr = bh * 0.5, bh * 0.5, SS * (3.2 if big else 2.6)
    ed.ellipse([dx - dr, dy - dr, dx + dr, dy + dr], fill=rgba(aur(0.0)))
    im = Image.alpha_composite(im, edge.filter(ImageFilter.GaussianBlur(SS * 1.6)))
    im = Image.alpha_composite(im, edge)
    return im.resize((w, h), Image.LANCZOS)


def key_paint(im, wd):
    """The key as painted on the page: a dark pill with a hairline, the caption, an unlit dot."""
    x, y, w, h = wd["x"], wd["y"], wd["w"], wd["h"]
    im.alpha_composite(rounded(w, h, h // 2, PILL, outline=(255, 255, 255, 36)), (x, y))
    d = Blend(im)
    dr = 3.2 if wd["big"] else 2.6
    d.ellipse([x + h / 2 - dr, y + h / 2 - dr, x + h / 2 + dr, y + h / 2 + dr], fill=(255, 255, 255, 40))
    size = 22 if wd["big"] else (15 if h < 36 else 16)
    text = wd["label"].upper() if wd["big"] else wd["label"]
    label(im, (x + w / 2 + h * 0.18, y + h / 2), text, size, TEXT, "mm", FONT_SEMI, track=3.0 if wd["big"] else 0.0)


# ---------------------------------------------------------------------------------------------------- images: waveform, rail, orb
def wave_frame(col, value):
    lv = value
    im = Image.new("RGBA", (COLW, WAVE_H), (0, 0, 0, 0))
    half = 1 + int(round(lv / float(WAVE_LEVELS - 1) * (WAVE_H // 2 - 4)))
    c = aur(col)
    px = im.load()
    for y in range(WAVE_H // 2 - half, WAVE_H // 2 + half):
        u = abs(y - WAVE_H / 2.0 + 0.5) / max(1.0, half)
        a = int((250 - 120 * u ** 1.5) * WAVE_ALPHA)
        for x in range(COLW - 1):
            px[x, y] = rgba(c, a)
    return im


def wave_strip(col):
    strip = Image.new("RGBA", (COLW, WAVE_H * WAVE_LEVELS), (0, 0, 0, 0))
    for f in range(WAVE_LEVELS):
        strip.paste(wave_frame(col, f), (0, f * WAVE_H))
    return strip


WAVE_TINTS = 20          # colour steps across the waveform (8 columns each)
WAVE_ALPHA = 0.62        # the waveform sits inside the strip, under the finger's light


def wave_window(im, x, y, w, h):
    im.alpha_composite(rounded(w + 20, h + 20, 14, PILL, outline=(255, 255, 255, 26)), (x - 10, y - 10))
    d = Blend(im)
    d.line([(x, y + h // 2), (x + w, y + h // 2)], fill=(255, 255, 255, 18), width=1)


def rail_strip(w):
    strip = Image.new("RGBA", (w, RAIL_H * RAIL_FRAMES), (0, 0, 0, 0))
    for f in range(RAIL_FRAMES):
        t = f / (RAIL_FRAMES - 1.0)
        big = Image.new("RGBA", (w * 2, RAIL_H * 2), (0, 0, 0, 0))
        mx = 12 + t * (w * 2 - 24)
        cy = RAIL_H
        dd = ImageDraw.Draw(big)
        dd.rounded_rectangle([mx - 11, cy - 7, mx + 11, cy + 7], radius=7, fill=rgba(aur(t)))
        g = big.filter(ImageFilter.GaussianBlur(5))
        big = Image.alpha_composite(g, big)
        ImageDraw.Draw(big).rounded_rectangle([mx - 4, cy - 3, mx + 4, cy + 3], radius=3, fill=(255, 255, 255, 230))
        strip.paste(big.resize((w, RAIL_H), Image.LANCZOS), (0, f * RAIL_H))
    return strip


def rail_paint(im, x, y, w):
    d = Blend(im)
    d.rounded_rectangle([x, y + RAIL_H // 2 - 1, x + w, y + RAIL_H // 2 + 1], radius=1, fill=(255, 255, 255, 34))
    for q in range(1, 10):
        xx = x + w * q / 10.0
        d.line([(xx, y + RAIL_H // 2 - 4), (xx, y + RAIL_H // 2 + 4)], fill=(255, 255, 255, 30 if q != 5 else 60), width=1)


def flock_points(n, seed, spread):
    """Starling-like points: a twisted, lopsided cloud (deterministic)."""
    rnd = random.Random(seed)
    pts = []
    for i in range(n):
        u = rnd.random()
        a = rnd.uniform(0, 2 * math.pi)
        r = (rnd.random() ** 0.6) * spread
        x = math.cos(a) * r * 1.25
        y = math.sin(a) * r * 0.78
        tw = 0.55 * math.sin(x * 2.2)                 # the twist that makes it read as a flock
        pts.append((x * 0.9 + 0.12 * y, y + tw * 0.45 * spread, u))
    return pts


def orb_strip():
    """The cloud: more birds as Density rises."""
    n_max = 420
    pts = flock_points(n_max, 7, 1.0)
    strip = Image.new("RGBA", (ORB, ORB * ORB_FRAMES), (0, 0, 0, 0))
    S = 3
    for f in range(ORB_FRAMES):
        t = f / (ORB_FRAMES - 1.0)
        n = int(10 + (n_max - 10) * t ** 1.4)
        big = Image.new("RGBA", (ORB * S, ORB * S), (0, 0, 0, 0))
        d = ImageDraw.Draw(big)
        c = ORB * S / 2.0
        rad = ORB * S * 0.34
        for x, y, u in pts[:n]:
            px_, py_ = c + x * rad, c + y * rad
            rr = S * (0.9 + 0.9 * u)
            col = aur(0.15 + 0.75 * (x * 0.5 + 0.5))
            d.ellipse([px_ - rr, py_ - rr, px_ + rr, py_ + rr], fill=rgba(col, 150 + 100 * u))
        g = big.filter(ImageFilter.GaussianBlur(S * 3))
        big = Image.alpha_composite(g, big)
        strip.paste(big.resize((ORB, ORB), Image.LANCZOS), (0, f * ORB))
    return strip


def halo_strip():
    """Behind the cloud: a mist that widens with Spray."""
    strip = Image.new("RGBA", (ORB, ORB * HALO_FRAMES), (0, 0, 0, 0))
    for f in range(HALO_FRAMES):
        t = f / (HALO_FRAMES - 1.0)
        im = Image.new("RGBA", (ORB, ORB), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        c = ORB / 2.0
        r = ORB * (0.20 + 0.26 * t)
        d.ellipse([c - r * 1.2, c - r * 0.85, c + r * 1.2, c + r * 0.85], fill=rgba(aur(0.45), int(60 + 40 * t)))
        im = im.filter(ImageFilter.GaussianBlur(ORB * (0.06 + 0.05 * t)))
        strip.paste(im, (0, f * ORB))
    return strip


# ---------------------------------------------------------------------------------------------------- images: touch
def beam_img(w, h, colour, core_a=235, dotted=False):
    """The cloud's beam: a fine bright core in a soft column of light, fading at both ends."""
    S = 4
    big = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    cx = w * S / 2.0
    for y in range(0, h * S, 1):
        t = y / float(h * S - 1)
        fade = min(1.0, min(t, 1.0 - t) / 0.12)
        if dotted and (y // (S * 4)) % 2:
            continue
        d.line([(cx - S * 0.8, y), (cx + S * 0.8, y)], fill=rgba(colour, int(core_a * fade)))
    glow_ = Image.new("RGBA", big.size, (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow_)
    for y in range(0, h * S, 2):
        t = y / float(h * S - 1)
        fade = min(1.0, min(t, 1.0 - t) / 0.2)
        gd.line([(cx - S * 4, y), (cx + S * 4, y)], fill=rgba(colour, int(70 * fade)))
    big = Image.alpha_composite(glow_.filter(ImageFilter.GaussianBlur(S * 3)), big)
    return big.resize((w, h), Image.LANCZOS)


def bracket_img(w, h, side):
    """An edge of the window the grains read from: a hairline with serifs that point into the window."""
    S = 4
    big = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    cx = w * S // 2
    col = aur(0.1 if side == "lo" else 0.85)
    d.line([(cx, S * 6), (cx, h * S - S * 6)], fill=rgba(col, 120), width=S)
    sx = cx + S * 6 if side == "lo" else cx - S * 6
    for yy in (S * 6, h * S - S * 6):
        d.line([(cx, yy), (sx, yy)], fill=rgba(col, 200), width=int(S * 1.5))
    return big.resize((w, h), Image.LANCZOS)


def puck_pad_img():
    """Under the finger: a small murmuration in a halo."""
    S = 3
    n = PUCK * S
    big = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    c = n / 2.0
    d.ellipse([c - n * 0.34, c - n * 0.34, c + n * 0.34, c + n * 0.34], fill=rgba(aur(0.4), 46))
    halo = big.filter(ImageFilter.GaussianBlur(S * 5))
    big = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    d.ellipse([c - n * 0.30, c - n * 0.30, c + n * 0.30, c + n * 0.30], outline=(255, 255, 255, 105), width=S)
    for x, y, u in flock_points(46, 11, 1.0):
        px_, py_ = c + x * n * 0.2, c + y * n * 0.2
        rr = S * (0.8 + 0.8 * u)
        d.ellipse([px_ - rr, py_ - rr, px_ + rr, py_ + rr], fill=rgba(aur(0.2 + 0.6 * (x * 0.5 + 0.5)), 200 + int(55 * u)))
    big = Image.alpha_composite(halo, Image.alpha_composite(big.filter(ImageFilter.GaussianBlur(S * 1.5)), big))
    return big.resize((PUCK, PUCK), Image.LANCZOS)




def puck_orb_img():
    w, S = 30, 4
    big = Image.new("RGBA", (w * S, w * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    c = w * S / 2.0
    d.ellipse([c - S * 9, c - S * 9, c + S * 9, c + S * 9], outline=(255, 255, 255, 120), width=int(S * 1.3))
    d.ellipse([c - S * 1.6, c - S * 1.6, c + S * 1.6, c + S * 1.6], fill=(255, 255, 255, 190))
    g = big.filter(ImageFilter.GaussianBlur(S * 2))
    return Image.alpha_composite(g, big).resize((w, w), Image.LANCZOS)




def two_frames(im):
    """A film strip of two equal frames (a Knob film strip needs two) for a picture shown under a condition."""
    w, h = im.size
    strip = Image.new("RGBA", (w, h * 2), (0, 0, 0, 0))
    strip.paste(im, (0, 0))
    strip.paste(im, (0, h))
    return strip


def hidden_strip(w, h, text):
    """What stands in for a hidden strip or pad."""
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    im.alpha_composite(rounded(w + 4, h + 4, 14, INK_BOT, outline=(255, 255, 255, 14)), (-2, -2))
    label(im, (w / 2, h / 2), text, 14, FAINT, "mm", FONT_MED)
    return two_frames(im)


def ends_img(w, h, left, right, centre=None):
    """Captions at the strip's two ends (and its rest point), shown while the strip's target matches."""
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    label(im, (14, 16), left, 14, MUTED, "lm", FONT_MED)
    label(im, (w - 14, 16), right, 14, MUTED, "rm", FONT_MED)
    if centre:
        label(im, (w / 2, h - 22), centre, 12, FAINT, "mm", FONT_MED)
    return two_frames(im)


def puck_strip_img():
    """The strip's light: a soft aurora capsule where the finger is, a bright core."""
    w, h = STRIP_LIGHT
    S = 4
    big = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    c = w * S / 2.0
    d.rounded_rectangle([c - S * 8, S * 4, c + S * 8, h * S - S * 4], radius=S * 8, fill=rgba(aur(0.45), 150))
    g = big.filter(ImageFilter.GaussianBlur(S * 4))
    big = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    d.rounded_rectangle([c - S * 2.2, S * 14, c + S * 2.2, h * S - S * 14], radius=S * 2, fill=(255, 255, 255, 240))
    return Image.alpha_composite(g, big).resize((w, h), Image.LANCZOS)


def touch_track(im, x, y, w, h):
    """The house look of a touch surface: a dark well with a hairline, a faint aurora breath along it."""
    im.alpha_composite(rounded(w + 20, h + 12, 16, PILL, outline=(255, 255, 255, 34)), (x - 10, y - 6))
    g = layer()
    gd = ImageDraw.Draw(g)
    for k in range(24):
        t = k / 23.0
        gd.ellipse([x + t * w - 50, y + h * 0.5 - 30, x + t * w + 50, y + h * 0.5 + 30], fill=rgba(aur(t), 7))
    im.alpha_composite(g.filter(ImageFilter.GaussianBlur(26)))


def strip_paint(im, x, y, w, h, wave):
    """The touch strip: a dark aurora track. 24 steps on its top and bottom edges, the rest point marked."""
    touch_track(im, x, y, w, h)
    if not wave:
        # the groove the light runs in: a glass tube lit faintly with the aurora, end to end
        gh, gx0, gx1 = 30, x + 18, x + w - 18
        gy = y + (h - gh) // 2
        tube = Image.new("RGBA", (gx1 - gx0, gh), (0, 0, 0, 0))
        tp = tube.load()
        for xx in range(gx1 - gx0):
            c = aur(xx / float(gx1 - gx0 - 1))
            for yy in range(gh):
                v = 1.0 - abs(yy - (gh - 1) / 2.0) / (gh / 2.0)
                tp[xx, yy] = rgba(c, int(14 + 46 * v ** 1.6))
        m = Image.new("L", tube.size, 0)
        ImageDraw.Draw(m).rounded_rectangle([0, 0, tube.size[0] - 1, gh - 1], radius=gh // 2, fill=255)
        tube.putalpha(Image.composite(tube.getchannel("A"), Image.new("L", tube.size, 0), m))
        g = layer()
        g.alpha_composite(tube, (gx0, gy))
        im.alpha_composite(g.filter(ImageFilter.GaussianBlur(10)))
        im.alpha_composite(g)
        Blend(im).rounded_rectangle([gx0, gy, gx1, gy + gh], radius=gh // 2, outline=(255, 255, 255, 30), width=1)
    d = Blend(im)
    for k in range(25):
        xx = x + w * k / 24.0
        if k == 12:
            d.line([(xx, y + 4), (xx, y + h - 4)], fill=rgba(aur(0.3), 46), width=1)
            for yy in (y + 4, y + h - 16):
                d.line([(xx, yy), (xx, yy + 12)], fill=rgba(aur(0.3), 170), width=2)
            continue
        tall = 10 if k % 12 == 0 else (7 if k % 2 == 0 else 4)
        a = 60 if k % 12 == 0 else 34
        d.line([(xx, y + 4), (xx, y + 4 + tall)], fill=(255, 255, 255, a), width=1)
        d.line([(xx, y + h - 4 - tall), (xx, y + h - 4)], fill=(255, 255, 255, a), width=1)


def cloudpad_paint(im, x, y, w, h):
    """The cloud pad framed like the strip: the same well and steps on its bottom and left edges, the axes named."""
    touch_track(im, x, y, w, h)
    d = Blend(im)
    cx, cy = x + w / 2.0, y + h / 2.0
    for k in range(13):
        xx = x + 10 + (w - 20) * k / 12.0
        tall = 9 if k in (0, 6, 12) else (6 if k % 2 == 0 else 3)
        d.line([(xx, y + h - 4 - tall), (xx, y + h - 4)], fill=(255, 255, 255, 60 if k == 6 else 34), width=1)
    for k in range(11):
        yy = y + 8 + (h - 16) * k / 10.0
        tall = 9 if k in (0, 5, 10) else (6 if k % 2 == 0 else 3)
        d.line([(x + 4, yy), (x + 4 + tall, yy)], fill=(255, 255, 255, 60 if k == 5 else 34), width=1)
    d.line([(cx - 6, cy), (cx + 6, cy)], fill=rgba(aur(0.3), 90), width=1)
    d.line([(cx, cy - 6), (cx, cy + 6)], fill=rgba(aur(0.3), 90), width=1)
    label(im, (x + 20, y + 14), "density", 12, FAINT, "lm", FONT_MED)
    label(im, (x + w - 22, y + h - 20), "spray", 12, FAINT, "rm", FONT_MED)
    d = Blend(im)
    d.polygon([(x + 12, y + 9), (x + 8, y + 16), (x + 16, y + 16)], fill=(255, 255, 255, 70))                # up
    d.polygon([(x + w - 10, y + h - 20), (x + w - 17, y + h - 24), (x + w - 17, y + h - 16)], fill=(255, 255, 255, 70))  # across


def head_paint(im, x, y, title):
    """A header over a touch surface: the sections' dot and caps."""
    Blend(im).ellipse([x, y - 3, x + 6, y + 3], fill=rgba(aur(0.1)))
    caps(im, (x + 14, y), title, 13, MUTED)


def chip_paint(im, wd):
    """A target chip as painted on the page: a key's pill with a caret, the live name is a Label over it."""
    x, y, w, h = wd["x"], wd["y"], wd["w"], wd["h"]
    im.alpha_composite(rounded(w, h, h // 2, PILL, outline=(255, 255, 255, 46)), (x, y))
    d = Blend(im)
    d.ellipse([x + h / 2 - 2.6, y + h / 2 - 2.6, x + h / 2 + 2.6, y + h / 2 + 2.6], fill=rgba(aur(0.3), 170))
    cx, cy = x + w - 18, y + h / 2.0
    d.polygon([(cx - 5, cy - 2), (cx + 5, cy - 2), (cx, cy + 4)], fill=rgba(aur(0.3), 210))
    d.line([(x + w - 34, y + 8), (x + w - 34, y + h - 8)], fill=(255, 255, 255, 24), width=1)


# ---- the pick-list over the hero (Open List = k shows list k)
LIST_ORDER = [TD_POSITION, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0]   # Position first, Off last (values: TouchDst)
LIST_COLS, LIST_CH, LIST_GAP, LIST_PAD, LIST_HEAD = 7, 52, 8, 16, 58
LIST_DONE = (112, 36)
LIST_TITLES = {1: "Touch strip goes to"}
LIST_HINTS = {1: "Position plays the knob itself;  the rest bend around their knob"}


def list_geom():
    cw = (WW + PAD_X + PAD_W - WX - WW - 2 * LIST_PAD - (LIST_COLS - 1) * LIST_GAP) // LIST_COLS
    pw = 2 * LIST_PAD + LIST_COLS * cw + (LIST_COLS - 1) * LIST_GAP
    rows = (len(LIST_ORDER) + LIST_COLS - 1) // LIST_COLS
    ph = LIST_HEAD + rows * LIST_CH + (rows - 1) * LIST_GAP + LIST_PAD
    px = WX + ((PAD_X + PAD_W - WX) - pw) // 2
    py = WY + WAVE_H // 2 - ph // 2
    cells = [(px + LIST_PAD + (j % LIST_COLS) * (cw + LIST_GAP), py + LIST_HEAD + (j // LIST_COLS) * (LIST_CH + LIST_GAP))
             for j in range(len(LIST_ORDER))]
    return dict(px=px, py=py, pw=pw, ph=ph, cw=cw, cells=cells,
                done=(px + pw - LIST_PAD - LIST_DONE[0], py + (LIST_HEAD - LIST_DONE[1]) // 2 - 2))


def list_panel(k, names):
    """The panel of one pick-list: title, a hint, the targets in their cells, a Done key (Buttons lie over them)."""
    g = list_geom()
    im = Image.new("RGBA", (g["pw"], g["ph"]), (0, 0, 0, 0))
    im.alpha_composite(rounded(g["pw"], g["ph"], 18, PANEL, outline=rgba(aur(0.3), 110), alpha=250))
    head_paint(im, LIST_PAD + 4, LIST_HEAD // 2 - 2, LIST_TITLES[k])
    label(im, (LIST_PAD + 220, LIST_HEAD // 2 - 2), LIST_HINTS[k], 14, FAINT, "lm", FONT_MED)
    for j, v in enumerate(LIST_ORDER):
        x, y = g["cells"][j][0] - g["px"], g["cells"][j][1] - g["py"]
        im.alpha_composite(rounded(g["cw"], LIST_CH, LIST_CH // 2, PILL, outline=(255, 255, 255, 40)), (x, y))
        label(im, (x + g["cw"] / 2, y + LIST_CH / 2), names[v], 18, TEXT if v else MUTED)
    dx, dy = g["done"][0] - g["px"], g["done"][1] - g["py"]
    im.alpha_composite(rounded(LIST_DONE[0], LIST_DONE[1], LIST_DONE[1] // 2, PILL, outline=(255, 255, 255, 46)), (dx, dy))
    label(im, (dx + LIST_DONE[0] / 2, dy + LIST_DONE[1] / 2), "Done", 16, TEXT)
    return im




def arrow2(d, a, b, col, head=7):
    """A double-headed arrow from a to b (on a Blend)."""
    (x0, y0), (x1, y1) = a, b
    d.line([a, b], fill=col, width=2)
    ang = math.atan2(y1 - y0, x1 - x0)
    for (px_, py_), base in ((b, ang + math.pi), (a, ang)):
        for da in (0.45, -0.45):
            d.line([(px_, py_), (px_ + head * math.cos(base + da), py_ + head * math.sin(base + da))], fill=col, width=2)


def draw_touchmap(im, x0, y0, fx=False):
    """The TOUCH page's map of the surface: the strip (the instrument's waveform in it) and the cloud pad."""
    bx, by, bw, bh = x0 + 80, y0 + 12, 470, 128
    strip_paint(im, bx, by, bw, bh, not fx)
    d = Blend(im)
    if not fx:
        rnd = random.Random(4)
        for c in range(94):
            t = c / 94.0
            a = (0.25 + 0.6 * abs(math.sin(t * 6.3)) * math.exp(-t * 0.8)) * (0.85 + 0.3 * rnd.random())
            half = max(1, int(a * (bh / 2 - 14)))
            d.rectangle([bx + c * 5, by + bh // 2 - half, bx + c * 5 + 3, by + bh // 2 + half], fill=rgba(aur(t), 60))
    lt = puck_strip_img().resize((24, 60), Image.LANCZOS)
    im.alpha_composite(lt, (int(bx + 0.36 * bw) - 12, by + bh // 2 - 30))
    col = (255, 255, 255, 110)
    arrow2(Blend(im), (bx + 6, by + bh + 20), (bx + bw - 6, by + bh + 20), col)
    im.alpha_composite(rounded(250, 22, 11, INK_BOT), (int(bx + bw / 2 - 125), by + bh + 9))
    label(im, (bx + bw / 2, by + bh + 20), "the strip:  Position, or a target", 16, LABEL)
    # where the strip goes (the live name is a Label beside this)
    caps(im, (x0 + 154, y0 + 210), "Strip goes to", 12, FAINT, "rm")
    # the cloud pad
    pw_, ph_ = 150, 124
    ox, oy = x0 + 660, by + bh // 2 + 14
    cloudpad_paint(im, ox - pw_ // 2, oy - ph_ // 2, pw_, ph_)
    halo = halo_strip().crop((0, 10 * ORB, ORB, 11 * ORB)).resize((104, 104), Image.LANCZOS)
    im.alpha_composite(halo, (ox - 52, oy - 52))
    orb = orb_strip().crop((0, 22 * ORB, ORB, 23 * ORB)).resize((104, 104), Image.LANCZOS)
    im.alpha_composite(orb, (ox - 52, oy - 52))
    label(im, (ox, oy + ph_ // 2 + 22), "the cloud pad", 14, FAINT, "mm", FONT_MED)


LFO_SHAPES = ["Sine", "Triangle", "Saw Up", "Saw Down", "Square", "Sample+Hold", "Drift"]


def lfo_curve(shape, x):
    if shape == 0:
        return math.sin(2 * math.pi * x)
    if shape == 1:
        p = (x + 0.25) % 1.0
        return 4 * p - 1 if p < 0.5 else 3 - 4 * p
    if shape == 2:
        return 2 * (x % 1.0) - 1
    if shape == 3:
        return 1 - 2 * (x % 1.0)
    if shape == 4:
        return 1.0 if (x % 1.0) < 0.5 else -1.0
    if shape == 5:
        vals = [0.6, -0.4, 0.9, -0.8, 0.1, 0.5, -0.2, -0.9, 0.7]
        return vals[int(x * 4.5) % len(vals)]
    return 0.7 * math.sin(2 * math.pi * x * 0.9 + 0.6) * math.cos(2 * math.pi * x * 0.37) + 0.2 * math.sin(2 * math.pi * x * 2.3)


def scope_strip(n):
    w, h = SCOPE
    strip = Image.new("RGBA", (w, h * n), (0, 0, 0, 0))
    for f in range(n):
        S = 4
        big = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
        d = ImageDraw.Draw(big)
        pts = []
        for i in range(0, w * S + 1, 2):
            x = i / float(w * S)
            pts.append((i, h * S / 2 - lfo_curve(f, x * 2) * h * S * 0.34))
        for i in range(len(pts) - 1):
            d.line([pts[i], pts[i + 1]], fill=rgba(aur(i / float(len(pts)))), width=int(S * 2.2))
        big = Image.alpha_composite(big.filter(ImageFilter.GaussianBlur(S * 2.5)), big)
        strip.paste(big.resize((w, h), Image.LANCZOS), (0, f * h))
    return strip


def pick_img(w, h, on):
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    if on:
        ImageDraw.Draw(im).rounded_rectangle([0, 0, w - 1, h - 1], radius=10, fill=(255, 255, 255, 22))
    return im


# ---------------------------------------------------------------------------------------------------- backgrounds
_BASE = []


def page_base():
    """Ink to aubergine, a breath of aurora high on the left, a faint flock drifting across the top."""
    if not _BASE:
        im = Image.new("RGB", (W, HT))
        px = im.load()
        rnd = random.Random(3)
        for y in range(HT):
            c = mix(INK_TOP, INK_BOT, (y / (HT - 1.0)) ** 0.9)
            for x in range(W):
                n = rnd.random() - 0.5                      # a whisper of dither against banding
                px[x, y] = (int(c[0] + n), int(c[1] + n), int(c[2] + n))
        im = im.convert("RGBA")
        g = layer()
        d = ImageDraw.Draw(g)
        d.ellipse([-260, -320, 560, 260], fill=rgba(aur(0.1), 30))
        d.ellipse([820, -300, 1500, 220], fill=rgba(aur(0.75), 22))
        im = Image.alpha_composite(im, g.filter(ImageFilter.GaussianBlur(120)))
        fl = layer()
        fd = ImageDraw.Draw(fl)
        for x, y, u in flock_points(260, 21, 1.0):
            px_, py_ = 640 + x * 520, 300 + y * 230
            fd.ellipse([px_ - 1, py_ - 1, px_ + 1, py_ + 1], fill=(220, 214, 255, int(10 + 14 * u)))
        im = Image.alpha_composite(im, fl)
        _BASE.append(im)
    return _BASE[0].copy()


def section_img(im, x0, y0, x1, y1, title, hint):
    w, h = x1 - x0, y1 - y0
    im.alpha_composite(rounded(w, h, 16, PANEL, outline=(255, 255, 255, 31), alpha=215), (x0, y0))
    if title:
        d = Blend(im)
        d.ellipse([x0 + 20, y0 + 19, x0 + 26, y0 + 25], fill=rgba(aur(0.1)))
        caps(im, (x0 + 34, y0 + 22), title, 13, MUTED)
        if hint:
            label(im, (x1 - 22, y0 + 22), hint, 14, FAINT, "rm", FONT_MED)


def draw_logo(im, x, y, text):
    f = logo_font(42 * SS, 300)
    track = 4 * SS
    widths = [f.getlength(ch) for ch in text]
    w = int(sum(widths) + track * (len(text) - 1)) + 8 * SS
    asc, desc = f.getmetrics()
    m = Image.new("L", (w, asc + desc + 8 * SS), 0)
    d = ImageDraw.Draw(m)
    xx = 4 * SS
    for ch, cw_ in zip(text, widths):
        d.text((xx, 4 * SS), ch, font=f, fill=255)
        xx += cw_ + track
    m = m.resize((w // SS, m.size[1] // SS), Image.LANCZOS)
    grad = Image.new("RGBA", m.size)
    gp = grad.load()
    for xx in range(m.size[0]):
        c = aur(0.05 + 0.8 * xx / m.size[0])
        for yy in range(m.size[1]):
            gp[xx, yy] = rgba(c)
    grad.putalpha(m)
    gl = grad.filter(ImageFilter.GaussianBlur(6))
    gl.putalpha(gl.getchannel("A").point(lambda v: v // 3))
    im.alpha_composite(gl, (x, y - m.size[1] // 2))
    im.alpha_composite(grad, (x, y - m.size[1] // 2))
    # a few birds leaving the last letter
    d = Blend(im)
    ex = x + m.size[0] - 4
    for i, (dx, dy) in enumerate([(6, -14), (14, -20), (20, -15), (27, -24), (33, -19)]):
        a = 200 - i * 30
        d.ellipse([ex + dx - 1.4, y + dy - 1.4, ex + dx + 1.4, y + dy + 1.4], fill=rgba(aur(0.8 + i * 0.04), a))


def draw_windows(im, cx, cy):
    """Three small grain windows: soft, tilted to a swell, tilted to a pluck."""
    shapes = [("smooth", 0.7, 0.0), ("swell", 0.9, -0.8), ("pluck", 0.9, 0.8)]
    for i, (name, s, tl) in enumerate(shapes):
        x0 = cx - 210 + i * 150
        w, h = 110, 52
        S = 4
        big = Image.new("RGBA", ((w + 8) * S, (h + 8) * S), (0, 0, 0, 0))
        d = ImageDraw.Draw(big)
        a = s * (1 - tl) * 0.5
        dd = s * (1 + tl) * 0.5
        pts = []
        for k in range(101):
            p = k / 100.0
            v = 1.0
            if p < a:
                v = 0.5 - 0.5 * math.cos(math.pi * p / a)
            if p > 1 - dd:
                v = min(v, 0.5 - 0.5 * math.cos(math.pi * (1 - p) / dd))
            pts.append(((4 + p * w) * S, (4 + h - v * h) * S))
        d.polygon(pts + [((4 + w) * S, (4 + h) * S), (4 * S, (4 + h) * S)], fill=rgba(aur(0.2 + 0.3 * i), 40))
        d.line(pts, fill=rgba(aur(0.2 + 0.3 * i), 220), width=int(S * 1.8))
        im.alpha_composite(big.resize((w + 8, h + 8), Image.LANCZOS), (x0 - 4, cy - h // 2 - 4))
        label(im, (x0 + w // 2, cy + h // 2 + 16), name, 14, FAINT, "mm", FONT_MED)


def draw_adsr(im, cx, cy, w=300, h=70, alpha=200):
    S = 4
    big = Image.new("RGBA", ((w + 8) * S, (h + 8) * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    pts = [(0, h), (w * 0.14, 0), (w * 0.34, h * 0.42), (w * 0.76, h * 0.42), (w, h)]
    P = [((4 + x) * S, (4 + y) * S) for x, y in pts]
    d.polygon(P + [((4 + w) * S, (4 + h) * S)], fill=rgba(aur(0.4), 30))
    for i in range(len(P) - 1):
        d.line([P[i], P[i + 1]], fill=rgba(aur(i / 4.0), alpha), width=int(S * 1.8))
    im.alpha_composite(big.resize((w + 8, h + 8), Image.LANCZOS), (cx - w // 2 - 4, cy - h // 2 - 4))
    for i, s in enumerate("ADSR"):
        label(im, (cx - w // 2 + [0.07, 0.24, 0.55, 0.88][i] * w, cy + h // 2 + 16), s, 13, FAINT, "mm", FONT_MED)


def draw_keyboard(im, cx, cy):
    d = Blend(im)
    n, kw, kh = 14, 20, 64
    x0 = cx - n * kw // 2
    for i in range(n):
        d.rounded_rectangle([x0 + i * kw + 1, cy - kh // 2, x0 + (i + 1) * kw - 1, cy + kh // 2], radius=3,
                            fill=(255, 255, 255, 22), outline=(255, 255, 255, 40))
    for i in range(n - 1):
        if i % 7 in (0, 1, 3, 4, 5):
            d.rounded_rectangle([x0 + (i + 1) * kw - 6, cy - kh // 2, x0 + (i + 1) * kw + 6, cy + 4], radius=2,
                                fill=(10, 8, 20, 230))
    for i, t in enumerate((0.2, 0.5, 0.8)):
        x = x0 + int(t * n * kw)
        d.ellipse([x - 3, cy + kh // 2 - 14, x + 3, cy + kh // 2 - 8], fill=rgba(aur(t)))


def draw_stereo(im, cx, cy):
    S = 4
    w, h = 340, 90
    big = Image.new("RGBA", (w * S, h * S), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    for k in range(5):
        pts = []
        for i in range(0, w * S + 1, 4):
            x = i / float(w * S)
            y = h * S / 2 + math.sin(x * 6.0 + k * 0.9) * h * S * (0.10 + 0.06 * k) * math.sin(math.pi * x)
            pts.append((i, y))
        d.line(pts, fill=rgba(aur(0.15 + 0.17 * k), 150), width=int(S * 1.4))
    big = Image.alpha_composite(big.filter(ImageFilter.GaussianBlur(S * 2)), big)
    im.alpha_composite(big.resize((w, h), Image.LANCZOS), (cx - w // 2, cy - h // 2))


def draw_room(im, cx, cy):
    d = Blend(im)
    for k in range(7):
        r = 14 + k * 16
        d.ellipse([cx - r * 1.5, cy - r * 0.62, cx + r * 1.5, cy + r * 0.62], outline=rgba(aur(0.2 + 0.1 * k), int(150 - 18 * k)), width=1)
    d.ellipse([cx - 4, cy - 4, cx + 4, cy + 4], fill=rgba(aur(0.1)))


def draw_echoes(im, cx, cy, h0=70, step=50):
    d = Blend(im)
    for k in range(7):
        x = cx - 3 * step + k * step
        h = h0 * (0.72 ** k)
        d.rounded_rectangle([x - 3, cy - h, x + 3, cy + h], radius=3, fill=rgba(aur(0.1 + 0.13 * k), int(220 - 22 * k)))


def draw_history(im, x, y, w, h):
    """The effect's ten seconds: a soft, made-up envelope, seconds marked, 'now' on the left."""
    wave_window(im, x, y, w, h)
    rnd = random.Random(10)
    d = Blend(im)
    env = 0.0
    for c in range(WAVE_COLS):
        t = c / float(WAVE_COLS)
        if rnd.random() < 0.08:
            env = rnd.uniform(0.5, 1.0)
        env *= 0.93
        a = (0.15 + env) * (1.0 - 0.75 * t)
        half = max(1, int(a * (h // 2 - 6)))
        d.rectangle([x + c * COLW, y + h // 2 - half, x + c * COLW + COLW - 2, y + h // 2 + half], fill=rgba(aur(t), int(110 - 60 * t)))
    for s in range(11):
        xx = x + w * s / 10.0
        d.line([(xx, y + h - 8), (xx, y + h - 2)], fill=(255, 255, 255, 50), width=1)
    label(im, (x + 8, y + 14), "now", 14, MUTED, "lm", FONT_MED)
    label(im, (x + w - 8, y + 14), "10 s ago", 14, MUTED, "rm", FONT_MED)


def draw_bg(L):
    im = page_base()
    for op in L.d:
        if op[0] == "section":
            section_img(im, op[1], op[2], op[3], op[4], op[5], op[6])
    for op in L.d:
        k = op[0]
        if k == "logo":
            draw_logo(im, op[1], op[2], op[3])
        elif k == "tagline":
            caps(im, (op[1] + 2, op[2]), op[3], 13, MUTED)
        elif k == "caption":
            caps(im, (op[1], op[2]), op[3], 12, FAINT)
        elif k == "note":
            for i, s in enumerate(op[3]):
                label(im, (op[1], op[2] + i * 26), s, 16, LABEL if i == 0 else MUTED, "lm", FONT_MED)
        elif k == "windows":
            draw_windows(im, op[1], op[2])
        elif k == "adsr":
            draw_adsr(im, op[1], op[2])
        elif k == "adsr_small":
            draw_adsr(im, op[1], op[2], 220, 60)
        elif k == "keyboard":
            draw_keyboard(im, op[1], op[2])
        elif k == "stereo":
            draw_stereo(im, op[1], op[2])
        elif k == "room":
            draw_room(im, op[1], op[2])
        elif k == "echoes":
            draw_echoes(im, op[1], op[2])
        elif k == "echoes_small":
            draw_echoes(im, op[1], op[2], 34, 34)
        elif k == "history":
            draw_history(im, op[1], op[2], op[3], op[4])
        elif k == "strip":
            strip_paint(im, op[1], op[2], op[3], op[4], op[5])
        elif k == "cloudpad":
            cloudpad_paint(im, op[1], op[2], op[3], op[4])
        elif k == "head":
            head_paint(im, op[1], op[2], op[3])
        elif k == "readcap":
            caps(im, (op[1], op[2]), op[3], 11, FAINT)
        elif k == "touchmap":
            draw_touchmap(im, op[1], op[2], op[3])
        elif k == "note_s":
            for i, t in enumerate(op[3]):
                label(im, (op[1], op[2] + i * 23), t, 15, LABEL if i == 0 else MUTED, "lm", FONT_MED)
        elif k == "hint":
            label(im, (op[1], op[2]), op[3], 14, MUTED, "lm", FONT_MED)
        elif k == "hint_c":
            label(im, (op[1], op[2]), op[3], 15, MUTED, "mm", FONT_MED)
        elif k == "slot":
            d = Blend(im)
            d.ellipse([op[1] - 15, op[2] - 15, op[1] + 15, op[2] + 15], outline=rgba(aur(0.1), 140), width=2)
            label(im, (op[1], op[2]), op[3], 17, TEXT)
        elif k == "arrow":
            d = Blend(im)
            x, y = op[1], op[2]
            d.line([(x, y - 12), (x, y + 6)], fill=(255, 255, 255, 50), width=2)
            d.polygon([(x - 6, y + 4), (x + 6, y + 4), (x, y + 12)], fill=(255, 255, 255, 60))
        elif k == "rowcap":
            caps(im, (op[1], op[2]), op[3], 12, FAINT)
    for wd in L.w:
        k = wd["kind"]
        if k == "knob":
            s, cx, cy = wd["size"], wd["cx"], wd["cy"]
            top = cy - s // 2
            if wd["label"]:
                label(im, (cx, top + wd["lab"]), wd["label"], 16 if s >= K else 15, LABEL)
            if wd["value"]:
                pw = wd["cw"] - 14
                im.alpha_composite(rounded(pw, 26, 13, PILL, outline=(255, 255, 255, 24)), (cx - pw // 2, top + wd["pill"]))
        elif k == "key":
            key_paint(im, wd)
        elif k == "chip":
            chip_paint(im, wd)
        elif k == "rail":
            rail_paint(im, wd["x"], wd["y"], wd["w"])
        elif k == "scope":
            im.alpha_composite(rounded(wd["w"] + 16, wd["h"] + 16, 12, PILL, outline=(255, 255, 255, 24)), (wd["x"] - 8, wd["y"] - 8))
            Blend(im).line([(wd["x"], wd["y"] + wd["h"] // 2), (wd["x"] + wd["w"], wd["y"] + wd["h"] // 2)],
                                            fill=(255, 255, 255, 18), width=1)
        elif k == "bline":
            im.alpha_composite(rounded(wd["w"], wd["h"], 12, PILL, outline=(255, 255, 255, 22)), (wd["x"], wd["y"]))
            if wd["mid"]:
                g = layer()
                ImageDraw.Draw(g).rounded_rectangle([wd["x"], wd["y"], wd["x"] + wd["w"], wd["y"] + wd["h"]], radius=12,
                                                    outline=rgba(aur(0.3), 230), width=2)
                im.alpha_composite(g.filter(ImageFilter.GaussianBlur(4)))
                im.alpha_composite(g)
                d = Blend(im)
                d.polygon([(wd["x"] + wd["w"] - 30, wd["y"] + wd["h"] // 2 - 7), (wd["x"] + wd["w"] - 30, wd["y"] + wd["h"] // 2 + 7),
                           (wd["x"] + wd["w"] - 18, wd["y"] + wd["h"] // 2)], fill=rgba(aur(0.3), 220))
    return im.convert("RGB")


# ---------------------------------------------------------------------------------------------------- TUI
def tlabel(colour, height, just="horizontallyCentred verticallyCentred"):
    return Obj([("version", 1),
                ("textStyle", obj(("version", 1),
                                  ("font", obj(("version", 1), ("name", FONT_NAME), ("style", "SemiBold"), ("height", float(height)))),
                                  ("colour", colour), ("justification", just), ("case", "Original"))),
                ("type", "Value"), ("handleName", "Data")])


def focus_child(w, h):
    return entry("focus", "Focus", obj(("version", 1), ("backgroundColour", "14ffffff"), ("outlineColour", argb(aur(0.3), 200)),
                                       ("backgroundInset", 2.0), ("outlineThickness", 1.0)),
                 "0 0 %d %d" % (w, h), "No", "Show", "WhenFocussed")


def knob_mode(wd):
    return "enc" if wd["enc"] else ("bip" if wd["bip"] else "uni")


def strip_name(wd):
    return "knob_%s.png" % knob_mode(wd) if wd["size"] == K else "knob_%s_%d.png" % (knob_mode(wd), wd["size"])


def cell_name(wd):
    return "cell_%s_%s_%d%s_%d" % ("q" if wd["qlink"] else "t", knob_mode(wd), wd["size"], "" if wd["value"] else "_n", wd["cw"])


def cell_def(wd):
    cw = wd["cw"]
    sz = wd["size"]
    sx = (cw - sz) // 2
    acts = []
    if wd["qlink"]:
        acts.append(action("Mouse Down", "Q-Link", "Data", ""))
    acts += [action("Double Click", "Show Overlay", "Data", "knob overlay"),
             action("Enter Pressed", "Show Overlay", "Data", "knob overlay")]
    children = [focus_child(cw, wd["ch"]), entry("strip", "Knob", knob_filmstrip_data(strip_name(wd), 128), "%d 0 %d %d" % (sx, sz, sz),
                                                "No", "Show", "Always")]
    if wd["value"]:
        children.append(entry("value", "Label", tlabel(argb(TEXT), 19.0 if sz >= K else 18.0), "10 %d %d 26" % (wd["pill"], cw - 20),
                              "No", "Show", "Always"))
    return component_definition(acts, children, "00000000")


def btn_name(s):
    return re.sub(r"[^a-z0-9]+", "_", s.lower()).strip("_")


def key_imgs(wd):
    tag = "%dx%d%s" % (wd["w"], wd["h"], "b" if wd["big"] else "")
    return "key_on_%s.png" % tag, "key_off_%s.png" % tag


NLIST = 3        # values of Open List: 0 closed, 1 the strip's list (2 was the ribbon's, removed in 0.3.1)


def build(pages_w, out_dir, program_qlinks):
    defs, seen = [], set()
    for _, L, _, _ in pages_w:
        for wd in L.w:
            if wd["kind"] == "knob" and cell_name(wd) not in seen:
                seen.add(cell_name(wd))
                defs.append((cell_name(wd), cell_def(wd)))
    has_wave = any(wd["kind"] == "wave" for _, L, _, _ in pages_w for wd in L.w)
    for t in range(WAVE_TINTS if has_wave else 0):
        defs.append(("wavecol %d" % t, component_definition([], [entry("strip", "Knob", knob_filmstrip_data("wave_%02d.png" % t, WAVE_LEVELS),
                                                                       "0 0 %d %d" % (COLW, WAVE_H), "No", "Show", "Always")], "00000000")))
    defs.append(("touchShield", component_definition([], [], "00000000")))
    bgc = argb(PANEL)
    defs.append(("knob overlay", overlay_component("KnobOverlay", knob_overlay_data(False), bgc)))

    def xy(xh, yh, img):
        return obj(("version", 1), ("xPositionHandle", xh), ("yPositionHandle", yh), ("image", img))

    def children(L):
        """Layers, bottom to top: controls and displays, markers, shields, live pads."""
        ch, marks, pads = [], [], []
        shields, chips = [], []
        for i, wd in enumerate(L.w):
            k = wd["kind"]
            if k == "shield":
                shields.append("%d %d %d %d" % bounds(wd))
                continue
            H = PR.H(wd["param"])
            remap = [("Data", H)]
            nm = "%s %d" % (btn_name(wd["param"]), i)
            b = "%d %d %d %d" % bounds(wd)
            if k == "knob":
                ch.append(entry(nm, cell_name(wd), obj(("version", 1), ("handleName", "Data")), b, "Yes", "Hide", "Always", remap=remap))
            elif k == "key":
                on, off = key_imgs(wd)
                ch.append(entry(nm, "Button", button_data(on, off, wd["idx"], wd["n"]), b, "No", "Hide", "Always", remap=remap))
            elif k == "text":
                ch.append(entry(nm, "Label", tlabel(argb(wd["colour"]), float(wd["size"]), wd["just"]), b, "No", "Show", "Always", remap=remap,
                                invalidating=[cond(n, ix) for n, ix in wd["conds"]] or None))
            elif k == "chip":
                # the live name (inset past the dot, short of the caret), then a clear key on Open List over it
                ch.append(entry(nm, "Label", tlabel(argb(TEXT), 17.0, "left verticallyCentred"),
                                "%d %d %d %d" % (wd["x"] + wd["h"] - 2, wd["y"], wd["w"] - wd["h"] - 36, wd["h"]), "No", "Show", "Always",
                                remap=remap))
                on = "chip_on_%dx%d.png" % (wd["w"], wd["h"])
                ch.append(entry(nm + " open", "Button", button_data(on, "clear_%dx%d.png" % (wd["w"], wd["h"]), wd["k"], NLIST),
                                b, "No", "Hide", "Always", remap=[("Data", PR.H("Open List"))]))
                chips.append(wd)
            elif k == "wave":
                for c in range(WAVE_COLS):
                    tint = c * WAVE_TINTS // WAVE_COLS
                    ch.append(entry("wave %03d" % (c + 1), "wavecol %d" % tint, obj(("version", 1), ("handleName", "Data")),
                                    "%d %d %d %d" % (wd["x"] + c * COLW, wd["y"], COLW, wd["h"]), "No", "Hide", "Always",
                                    remap=[("Data", "Parameter %d" % (PR["Wave 001"]["index"] + c))]))
            elif k == "rail":
                ch.append(entry(nm, "Knob", knob_filmstrip_data("rail.png", RAIL_FRAMES), b, "No", "Hide", "Always", remap=remap))
            elif k == "drag":
                # a clear layer over the waveform and the rail: drag sideways to move the cloud (and it keeps every
                # touch off the columns below)
                ch.append(entry(nm, "Knob", knob_filmstrip_data("clear.png", 2, "Horizontal"), b, "No", "Hide", "Always", remap=remap))
            elif k == "orb":
                hb = "%d %d %d %d" % (wd["x"], wd["y"], wd["w"], wd["h"])
                ch.append(entry("halo %d" % i, "Knob", knob_filmstrip_data("halo.png", HALO_FRAMES), hb, "No", "Hide", "Always",
                                remap=[("Data", PR.H(wd["halo"]))]))
                ch.append(entry("orb %d" % i, "Knob", knob_filmstrip_data("orb.png", ORB_FRAMES), hb, "No", "Hide", "Always", remap=remap))
                shields.append(hb)
            elif k == "scope":
                ch.append(entry(nm, "Knob", knob_filmstrip_data("scope.png", len(LFO_SHAPES)), b, "No", "Hide", "Always", remap=remap))
                shields.append(b)
            elif k == "mark":
                marks.append(entry("mark %d" % i, "XYPad", xy(H, PR.H("Mid"), wd["img"]), b, "No", "Show", "Always",
                                   invalidating=[cond(n, ix) for n, ix in wd["conds"]] or None))
            elif k == "cover":
                ch.append(entry(nm, "Knob", knob_filmstrip_data(wd["img"], 2), b, "No", "Hide", "Always", remap=remap,
                                invalidating=[cond(n, ix) for n, ix in wd["conds"]]))
            elif k == "pad":
                # a pad per Spring state (the twin resets its axis when the finger lifts); the show switch hides both
                for st in ((0, 1) if wd["spring"] else (None,)):
                    xh, yh = H, PR.H(wd["yparam"])
                    if st == 1:
                        if wd["axis"] == "x":
                            xh = "ResetOnGestureEnd/" + xh
                        else:
                            yh = "ResetOnGestureEnd/" + yh
                    dn = "pad %s %s%s" % (btn_name(wd["param"]), btn_name(wd["yparam"]), "" if st is None else " s%d" % st)
                    if dn not in seen:
                        seen.add(dn)
                        defs.append((dn, component_definition([], [entry("pad", "XYPad", xy(xh, yh, wd["puck"]),
                                                                         "0 0 %d %d" % (wd["w"], wd["h"]), "No", "Show", "Always")],
                                                              "00000000")))
                    inv = (([cond(wd["on"], 1)] if wd["on"] else []) + ([cond(wd["spring"], st)] if st is not None else [])
                           + [cond(n, ix) for n, ix in wd["conds"]])
                    pads.append(entry("%s %d" % (dn, i), dn, obj(("version", 1), ("handleName", "Data")), b, "No", "Show", "Always",
                                      invalidating=inv or None))
            elif k == "bline":
                ch.append(entry(nm, "Label", tlabel(argb(TEXT), 21.0, "left verticallyCentred"),
                                "%d %d %d %d" % (wd["x"] + 22, wd["y"], wd["w"] - 60, wd["h"]), "No", "Show", "Always", remap=remap))
                ch.append(entry(nm + " pick", "Button", button_data("pick_on.png", "pick_off.png", 1, 1), b, "No", "Hide", "Always",
                                remap=[("Data", PR.H(wd["pick"]))]))
        ch += marks
        for j, sb in enumerate(shields):
            ch.append(entry("shield %d" % j, "touchShield", obj(("version", 1), ("handleName", "Data")), sb, "No", "Show", "Always"))
        # the pick-lists, last = on top of everything; each shows only while Open List names it
        lists = []
        g = list_geom()
        ropen = [("Data", PR.H("Open List"))]
        for wd in chips:
            k_open = wd["k"]
            vis = [cond("Open List", k_open)]
            n = len(PR[wd["param"]]["choices"])
            lists.append(entry("list %d dim" % k_open, "Button", button_data("list_dim.png", "list_dim.png", 0, NLIST), "0 0 %d %d" % (W, HT),
                               "No", "Hide", "Always", remap=ropen, invalidating=vis))
            lists.append(entry("list %d panel" % k_open, "Button", button_data("list_%d.png" % k_open, "list_%d.png" % k_open, k_open, NLIST),
                               "%d %d %d %d" % (g["px"], g["py"], g["pw"], g["ph"]), "No", "Hide", "Always", remap=ropen, invalidating=vis))
            for j, v in enumerate(LIST_ORDER):
                cx_, cy_ = g["cells"][j]
                lists.append(entry("list %d %d" % (k_open, v), "Button", button_data("opt_on.png", "opt_off.png", v, n),
                                   "%d %d %d %d" % (cx_, cy_, g["cw"], LIST_CH), "No", "Hide", "Always",
                                   remap=[("Data", PR.H(wd["param"]))], invalidating=vis))
            lists.append(entry("list %d done" % k_open, "Button", button_data("done_on.png", "done_off.png", 0, NLIST),
                               "%d %d %d %d" % (g["done"][0], g["done"][1], LIST_DONE[0], LIST_DONE[1]), "No", "Hide", "Always",
                               remap=ropen, invalidating=vis))
        return ch + pads + lists

    keys = []
    for pg, _, _, _ in pages_w:
        if pg["key"] not in keys:
            keys.append(pg["key"])
    tabs, qmaps = [], []
    sub = {k: 0 for k in keys}
    for pg, L, rects, _ in pages_w:
        fk = keys.index(pg["key"])
        si = sub[pg["key"]]
        sub[pg["key"]] += 1
        bg = "bg_%s.png" % btn_name(pg["tab"])
        tabs.append(obj(("version", 1), ("tabName", pg["tab"]), ("fnKeyIndex", fk), ("fnKeySubIndex", si),
                        ("componentDefinition", component_definition([], children(L), argb(INK_BOT), bg_image=bg)),
                        ("qlinkBoundsData", rects)))
        m = {}
        for g, (_, ids) in enumerate(pg["groups"]):
            for c, pid in enumerate(ids):
                m[13 + c - 4 * g] = PR[pid]["index"]
        qmaps.append(obj(("Tab", fk + 1), ("SubTab", si + 1), ("Bank Direction", "RowTopDown"),
                         ("Q-Links", Obj(("Q-Link %d" % q, m.get(q, -1)) for q in range(1, 17)))))
    reps = [obj(("key", "Parameter %d" % p["index"]), ("value", list(p["choices"]))) for p in PR.list if p["kind"] in ("choice",) and p["choices"]]
    page = obj(("version", 1),
               ("componentDefinitions", obj(("version", 2), ("importFiles", []),
                                            ("localComponentDefinitions", [obj(("key", k), ("value", v)) for k, v in defs]))),
               ("replacementStrings", reps),
               ("info", obj(("version", 1), ("type", "CompleteDescription"))),
               ("tabs", tabs))
    prog = Obj(("Q-Link %d" % (i + 1), PR[n]["index"]) for i, n in enumerate(program_qlinks))
    ql = obj(("version", 4), ("info", obj(("version", 1), ("type", "CompleteDescription"))),
             ("Screen Mode Q-Links", obj(("version", 4), ("map", qmaps))),
             ("Program Mode Q-Links", prog))
    with open(os.path.join(out_dir, "TUI.json"), "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(obj(("pageData", page))) + "\n")
    with open(os.path.join(out_dir, "Q-Links.json"), "w", encoding="utf-8", newline="\n") as f:
        f.write(dump_json(ql) + "\n")
    return len(tabs), keys


# ---------------------------------------------------------------------------------------------------- previews
def demo_wave(path):
    """Column levels from a WAV (the same square-root peak overview the plugin draws), or a made-up cloud."""
    cols = []
    try:
        with open(path, "rb") as f:
            data = f.read()
        ch = struct.unpack("<H", data[22:24])[0]
        i = data.index(b"data")
        n = struct.unpack("<I", data[i + 4:i + 8])[0]
        raw = data[i + 8:i + 8 + n]
        count = len(raw) // 2
        samples = struct.unpack("<%dh" % count, raw[:count * 2])
        frames = count // ch
        for c in range(WAVE_COLS):
            a, b = c * frames // WAVE_COLS, (c + 1) * frames // WAVE_COLS
            pk = max((abs(samples[j * ch]) for j in range(a, b, 7)), default=0) / 32768.0
            cols.append(int(round(math.sqrt(min(1.0, pk)) * (WAVE_LEVELS - 1))))
    except Exception:
        for c in range(WAVE_COLS):
            t = c / float(WAVE_COLS)
            cols.append(int((0.3 + 0.6 * abs(math.sin(t * 7.0)) * math.exp(-t)) * (WAVE_LEVELS - 1)))
    return cols


DEMO_LINES = ["[ Built-in Sources ]", "[ Field Recordings ]", "[ Vocals ]", "Choir Swell Am.wav", "Glass Harp C3.wav",
              "Night Train.wav", "Piano Felt C3.wav"]


def preview(bg, L, assets, qrect, wave_cols, open_list=0):
    im = bg.convert("RGBA")
    d = ImageDraw.Draw(im, "RGBA")
    tw = font(FONT_SEMI, 17)
    for wd in L.w:
        k = wd["kind"]
        x, y, w, h = bounds(wd)
        if k == "shield":
            continue
        p = PR[wd["param"]]
        if k == "knob":
            st = assets[strip_name(wd)]
            sz = wd["size"]
            fi = int(round(p["default"] * 127))
            im.alpha_composite(st.crop((0, fi * sz, sz, (fi + 1) * sz)), (wd["cx"] - sz // 2, y))
            if wd["value"]:
                d.text((wd["cx"], y + wd["pill"] + 13), p["display"], font=tw if sz >= K else font(FONT_SEMI, 16),
                       fill=rgba(TEXT), anchor="mm")
        elif k == "key":
            cur = int(round(p["default"] * max(1, (len(p["choices"]) - 1) if p["choices"] else 1)))
            lit = (cur == wd["idx"]) if wd["n"] > 1 else cur >= 1
            on, off = key_imgs(wd)
            im.alpha_composite(assets[on if lit else off], (x, y))
        elif k == "text":
            if not all(cond_holds(n, ix) for n, ix in wd["conds"]):
                continue
            s = {"Status": "A: Glass Pad   8.00 s  stereo  44.1 kHz", "Path": "/media/MPC-SSD/Murmur Samples"}.get(wd["param"], p["display"])
            if wd["param"] in ("Strip To", "Ribbon To"):
                s = p["choices"][int(round(p["default"] * (len(p["choices"]) - 1)))]
            anchor = "mm" if "horizontallyCentred" in wd["just"] else ("rm" if wd["just"].startswith("right") else "lm")
            ax = {"mm": x + w // 2, "rm": x + w, "lm": x}[anchor]
            d.text((ax, y + h // 2), s, font=font(FONT_SEMI, int(wd["size"] * 0.92)), fill=rgba(wd["colour"]), anchor=anchor)
        elif k == "chip":
            s = p["choices"][int(round(p["default"] * (len(p["choices"]) - 1)))]
            d.text((x + h - 2, y + h // 2), s, font=font(FONT_SEMI, 16), fill=rgba(TEXT), anchor="lm")
            if open_list == wd["k"]:
                im.alpha_composite(assets["chip_on_%dx%d.png" % (w, h)], (x, y))
        elif k == "bline":
            n = int(wd["param"].split()[-1])
            d.text((x + 22, y + h // 2), DEMO_LINES[n - 1], font=font(FONT_SEMI, 20), fill=rgba(TEXT), anchor="lm")
        elif k == "wave":
            for c in range(WAVE_COLS):
                im.alpha_composite(wave_frame(c / float(WAVE_COLS), wave_cols[c]), (x + c * COLW, y))
        elif k == "rail":
            fi = int(round(p["default"] * (RAIL_FRAMES - 1)))
            im.alpha_composite(assets["rail.png"].crop((0, fi * RAIL_H, w, (fi + 1) * RAIL_H)), (x, y))
        elif k == "orb":
            hp = PR[wd["halo"]]
            fh = int(round(hp["default"] * (HALO_FRAMES - 1)))
            fo = int(round(p["default"] * (ORB_FRAMES - 1)))
            im.alpha_composite(assets["halo.png"].crop((0, fh * ORB, ORB, (fh + 1) * ORB)), (x, y))
            im.alpha_composite(assets["orb.png"].crop((0, fo * ORB, ORB, (fo + 1) * ORB)), (x, y))
        elif k == "scope":
            fi = int(round(p["default"] * (len(LFO_SHAPES) - 1)))
            im.alpha_composite(assets["scope.png"].crop((0, fi * h, w, (fi + 1) * h)), (x, y))
        elif k == "mark":
            if all(int(round(PR[n]["default"] * ((len(PR[n]["choices"]) - 1) if PR[n]["choices"] else 1))) == ix for n, ix in wd["conds"]):
                g = assets[wd["img"]]
                im.alpha_composite(g, (int(x + p["default"] * w - g.size[0] / 2), int(y + h / 2 - g.size[1] / 2)))
        elif k == "cover":
            if all(cond_holds(n, ix) for n, ix in wd["conds"]):
                im.alpha_composite(assets[wd["img"]].crop((0, 0, w, h)), (x, y))
        elif k == "pad":
            if wd["on"] and PR[wd["on"]]["default"] < 0.5:
                continue
            if not all(cond_holds(n, ix) for n, ix in wd["conds"]):
                continue
            g = assets[wd["puck"]]
            yv = PR[wd["yparam"]]["default"]
            im.alpha_composite(g, (int(x + p["default"] * w - g.size[0] / 2), int(y + (1.0 - yv) * h - g.size[1] / 2)))
    if qrect and not open_list:
        x, y, w, h = map(int, qrect.split())
        d.rounded_rectangle([x, y, x + w, y + h], radius=10, outline=(255, 170, 60, 255), width=3)
    if open_list:
        chip = [wd for wd in L.w if wd["kind"] == "chip" and wd["k"] == open_list][0]
        p = PR[chip["param"]]
        cur = int(round(p["default"] * (len(p["choices"]) - 1)))
        g = list_geom()
        im.alpha_composite(assets["list_dim.png"])
        im.alpha_composite(assets["list_%d.png" % open_list], (g["px"], g["py"]))
        j = LIST_ORDER.index(cur)
        im.alpha_composite(assets["opt_on.png"], g["cells"][j])
    return im.convert("RGB")


# ---------------------------------------------------------------------------------------------------- main
def main():
    global PR
    ap = argparse.ArgumentParser()
    ap.add_argument("plugin", choices=["murmur", "fx"])
    ap.add_argument("params")
    ap.add_argument("out")
    ap.add_argument("--preview")
    ap.add_argument("--wave", default=os.path.join(HERE, "..", "Content", "Samples", "01 Glass Pad.wav"))
    a = ap.parse_args()
    PR = Params(a.params)
    pages = MURMUR_PAGES if a.plugin == "murmur" else FX_PAGES
    progq = MURMUR_PROGRAM_QLINKS if a.plugin == "murmur" else FX_PROGRAM_QLINKS
    laid = [(pg,) + page_layout(pg) for pg in pages]
    if os.path.isdir(a.out):
        shutil.rmtree(a.out)
    os.makedirs(a.out)
    assets = {}

    def save(name, im):
        assets[name] = im
        im.save(os.path.join(a.out, name), optimize=True)

    kinds = {k for _, L, _ in laid for wd in L.w for k in [wd["kind"]]}
    knobs = {(strip_name(wd), wd["size"], knob_mode(wd)) for _, L, _ in laid for wd in L.w if wd["kind"] == "knob"}
    for nm, size, mode in sorted(knobs):
        save(nm, knob_strip(size, mode))
    for _, L, _ in laid:
        for wd in L.w:
            if wd["kind"] == "key":
                on, off = key_imgs(wd)
                if on not in assets:
                    save(on, key_img(wd["w"], wd["h"], True, wd["big"]))
                    save(off, key_img(wd["w"], wd["h"], False, wd["big"]))
            if wd["kind"] == "bline" and "pick_on.png" not in assets:
                save("pick_on.png", pick_img(wd["w"], wd["h"], True))
                save("pick_off.png", pick_img(wd["w"], wd["h"], False))
    if "wave" in kinds:
        for t in range(WAVE_TINTS):
            save("wave_%02d.png" % t, wave_strip((t + 0.5) / WAVE_TINTS))
    if "rail" in kinds:
        save("rail.png", rail_strip(COLW * WAVE_COLS))
        save("clear.png", Image.new("RGBA", (COLW * WAVE_COLS, 2 * (WAVE_H + 12 + RAIL_H + 8)), (0, 0, 0, 0)))
    if "orb" in kinds:
        save("orb.png", orb_strip())
        save("halo.png", halo_strip())
    if "mark" in kinds:
        save("mk_now.png", beam_img(18, WAVE_H, (240, 236, 255)))
        save("mk_now2.png", beam_img(18, WAVE_H, aur(0.95), 200, dotted=True))
        save("mk_lo.png", bracket_img(16, WAVE_H, "lo"))
        save("mk_hi.png", bracket_img(16, WAVE_H, "hi"))
    if "pad" in kinds:
        save("puck_strip.png", puck_strip_img())
        save("puck_pad.png", puck_pad_img())
        save("puck_orb.png", puck_orb_img())
    covers = {wd["img"] for _, L, _ in laid for wd in L.w if wd["kind"] == "cover"}
    fx = a.plugin == "fx"
    make_cover = {"strip_off.png": lambda: hidden_strip(WW, WAVE_H, "touch strip hidden  -  show it on the TOUCH page"),
                  "pad_off.png": lambda: hidden_strip(PAD_W, WAVE_H, "hidden"),
                  "ends_pos.png": lambda: ends_img(WW, WAVE_H, "now", "10 s ago" if fx else "end"),
                  "ends_bend.png": lambda: ends_img(WW, WAVE_H, "-", "+", "the knob")}
    for nm in sorted(covers):
        save(nm, make_cover[nm]())
    chips = [wd for _, L, _ in laid for wd in L.w if wd["kind"] == "chip"]
    for wd in chips:
        tag = "%dx%d" % (wd["w"], wd["h"])
        if "chip_on_%s.png" % tag not in assets:
            save("chip_on_%s.png" % tag, key_img(wd["w"], wd["h"], True))
            save("clear_%s.png" % tag, Image.new("RGBA", (wd["w"], wd["h"]), (0, 0, 0, 0)))
    if chips:
        g = list_geom()
        for k in sorted({wd["k"] for wd in chips}):
            save("list_%d.png" % k, list_panel(k, PR[[wd for wd in chips if wd["k"] == k][0]["param"]]["choices"]))
        save("list_dim.png", Image.new("RGBA", (W, HT), (6, 4, 16, 168)))
        save("opt_on.png", key_img(g["cw"], LIST_CH, True))
        save("opt_off.png", Image.new("RGBA", (g["cw"], LIST_CH), (0, 0, 0, 0)))
        save("done_on.png", key_img(LIST_DONE[0], LIST_DONE[1], True))
        save("done_off.png", Image.new("RGBA", LIST_DONE, (0, 0, 0, 0)))
    if "scope" in kinds:
        save("scope.png", scope_strip(len(LFO_SHAPES)))
    pages_w = []
    for pg, L, rects in laid:
        bg = draw_bg(L)
        bg.save(os.path.join(a.out, "bg_%s.png" % btn_name(pg["tab"])), optimize=True)
        pages_w.append((pg, L, rects, bg))
    ntabs, keys = build(pages_w, a.out, progq)
    if a.preview:
        os.makedirs(a.preview, exist_ok=True)
        prefix = PR.name + " - "
        for f in os.listdir(a.preview):
            if f.startswith(prefix):
                os.remove(os.path.join(a.preview, f))
        cols = demo_wave(a.wave)
        for n, (pg, L, rects, bg) in enumerate(pages_w):
            pv = preview(bg, L, assets, rects[0] if rects else None, cols)
            pv.save(os.path.join(a.preview, "%s%02d %s %s.png" % (prefix, n + 1, pg["key"], pg["tab"])))
            if n == 0 and any(wd["kind"] == "chip" for wd in L.w):
                pv = preview(bg, L, assets, None, cols, open_list=1)
                pv.save(os.path.join(a.preview, "%s%02d %s %s (pick-list).png" % (prefix, n + 1, pg["key"], pg["tab"])))
    total = sum(os.path.getsize(os.path.join(a.out, n)) for n in os.listdir(a.out))
    print("make_skin: %s: %d tabs on %d function keys (%s), %d files, %.1f KB" % (PR.name, ntabs, len(keys), ", ".join(keys),
                                                                                 len(os.listdir(a.out)), total / 1024))


if __name__ == "__main__":
    main()
