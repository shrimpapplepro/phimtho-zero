#!/usr/bin/env python3
"""Generates the 24 looks in assets/luts/ from the settings below.

    pip install numpy pillow
    python3 tools/make_looks.py [out dir]

Each look is designed here, in OKLab, from nothing but these numbers: no other LUT is read or
matched. Output is a 32-point strip PNG (see README, "Your own looks").
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image

N = 32
KNEE = .6  # share of the available chroma that passes untouched

# Hue centres in OKLCh degrees.
RED, SKIN, YELLOW, GREEN, CYAN, BLUE, VIOLET = 27, 58, 105, 142, 195, 262, 320

# ev      brightness, about stops of midtone          con    contrast (0 = none, below 0.45)
# black   where black lands, white  where white lands (perceptual lightness, 0..1)
# sat     chroma multiplier                           fade   how much highlights lose colour
# temp    + warm / - cool, tint  + magenta / - green  (OKLab shift, scaled by lightness)
# sh, hi  (hue, strength) tint of shadows / highlights
# hues    {centre: (hue shift in degrees, chroma multiplier, lightness shift)}
# mono    black & white: the (r, g, b) weights of the conversion, in linear light
LOOKS = {
    # Balanced & vivid
    # Clean slide film: crisp, neutral, a touch cool.
    "p100f": dict(ev=.08, con=.16, sat=.98, fade=.1, temp=-.006, sh=(262, .016), hues={BLUE: (4, 1.12, -.02), GREEN: (6, 1.0, -.01)}),
    # Soft portrait negative: bright, open, pastel, minty shadows.
    "nc160": dict(ev=.35, con=-.12, black=.07, white=.98, sat=.82, fade=.4, tint=-.004, sh=(170, .022),
                  hues={SKIN: (4, 1.02, .03), GREEN: (12, .75, .03), BLUE: (-16, .80, .04)}),
    # Airy and calm: cyan skies, gentle skin.
    "serenity": dict(ev=.25, con=.04, black=.02, sat=.95, fade=.2, temp=-.014, hi=(220, .010),
                     hues={BLUE: (-22, 1.15, .06), GREEN: (12, .95, .02), SKIN: (-3, 1.05, .02)}),
    # Dense, glossy slide.
    "positive": dict(ev=-.22, con=.42, sat=1.22, fade=.05, sh=(275, .026), hi=(85, .016), hues={BLUE: (6, 1.15, -.08), RED: (4, 1.1, -.03), SKIN: (0, .92, 0)}),
    # Loud landscape colour: magenta-leaning, heavy greens.
    "vivid": dict(con=.30, sat=1.50, fade=.05, tint=.008, hues={GREEN: (10, 1.25, -.06), BLUE: (10, 1.2, -.06), RED: (-6, 1.1, 0), SKIN: (-6, .84, 0)}),
    # Warm & golden
    # Creamy portrait film: lifted, peach skin, soft blues.
    "p160": dict(ev=.40, con=-.04, black=.05, white=.985, sat=.90, fade=.3, temp=.020, tint=.003, hi=(62, .020),
                 hues={SKIN: (-4, 1.12, .03), GREEN: (-18, .70, .03), BLUE: (-12, .72, .05)}),
    # Daylight movie stock: gold light, teal shade.
    "c50d": dict(ev=.05, con=.22, black=.02, sat=1.06, fade=.1, temp=.004, sh=(205, .040), hi=(85, .036),
                 hues={BLUE: (-30, 1.0, 0), GREEN: (-8, .90, 0)}),
    # Evening light, otherwise honest.
    "warm": dict(con=.10, sat=1.05, fade=.1, temp=.034, tint=.004, hues={BLUE: (4, .85, 0)}),
    # Old consumer negative: olive shadows, salmon reds, faded black.
    "negative": dict(ev=.05, con=.16, black=.10, white=.95, sat=1.0, fade=.2, temp=.020, sh=(135, .048), hi=(55, .030),
                     hues={RED: (14, 1.1, .02), GREEN: (-26, .85, 0), BLUE: (-44, .80, .02)}),
    # Holiday gold: rich yellows.
    "amber": dict(ev=.15, con=.26, black=.02, white=.985, sat=1.25, temp=.044, tint=-.004, fade=.05, hi=(98, .038),
                  hues={YELLOW: (-6, 1.2, .02), RED: (10, 1.12, 0), GREEN: (-12, 1.1, 0), BLUE: (-6, .80, -.02)}),
    # Lamp light: nearly everything goes orange.
    "warm-amber": dict(ev=-.08, con=.20, black=.04, white=.93, sat=.66, temp=.075, tint=.008, sh=(45, .040), hi=(70, .050), fade=.0,
                       hues={BLUE: (0, .35, -.02), GREEN: (-30, .6, 0)}),
    # Tarnished metal: dry, olive-gold, little colour.
    "blass": dict(ev=-.12, con=.26, black=.03, white=.94, sat=.46, temp=.026, tint=-.005, sh=(110, .026), hi=(95, .036), fade=.1,
                  hues={BLUE: (-30, .6, -.02)}),
    # Magazine slide: deep reds, inky skies, dark.
    "kc64": dict(ev=-.30, con=.36, black=.01, sat=1.12, temp=.018, tint=.006, fade=.1, sh=(20, .022),
                 hues={RED: (-6, 1.32, -.05), YELLOW: (-10, 1.15, 0), BLUE: (-12, .95, -.14), GREEN: (14, .62, -.08)}),
    # Editorial & cinema
    # Documentary: muted, hard, steel blue.
    "chrome": dict(ev=-.10, con=.28, black=.03, white=.96, sat=.66, fade=.3, temp=-.008, sh=(250, .018),
                   hues={BLUE: (-10, .85, -.10), RED: (0, 1.0, -.06), GREEN: (-14, .70, -.06), SKIN: (0, 1.15, 0)}),
    # The same idea, darker and teal.
    "chrome-ii": dict(ev=-.38, con=.30, black=.05, white=.93, sat=.62, fade=.2, temp=.0, tint=-.006, sh=(195, .040), hi=(75, .022),
                      hues={BLUE: (-38, 1.0, -.10), RED: (6, 1.25, -.04), GREEN: (6, .7, -.05), SKIN: (4, 1.25, 0)}),
    # Studio portrait: contrast, rosy and clean.
    "negative-hc": dict(ev=.22, con=.40, black=.01, white=.99, sat=.88, fade=.35, tint=.010, sh=(300, .016),
                        hues={SKIN: (-8, 1.05, .03), GREEN: (6, .75, -.02), BLUE: (8, .85, 0)}),
    # Ungraded film scan: flat, quiet, slightly green.
    "cinema": dict(ev=.05, con=-.26, black=.10, white=.88, sat=.58, fade=.1, tint=-.006, sh=(190, .016), hues={SKIN: (0, 1.3, 0)}),
    # Sixties cinema: aqua and cream, red that stays red.
    "french": dict(ev=.10, con=.08, black=.10, white=.93, sat=.92, fade=.1, temp=.0, tint=-.016, sh=(185, .060), hi=(100, .038),
                   hues={RED: (-4, 1.35, -.02), BLUE: (-52, .95, .02), GREEN: (18, .9, 0)}),
    # Silver left in the print.
    "bleach": dict(ev=.0, con=.44, black=.0, white=1.0, sat=.28, fade=.3, temp=-.004, sh=(240, .008), hues={RED: (0, 1.3, -.02)}),
    # Cool & night
    # Tungsten film outdoors: blue world, glowing reds.
    "c800t": dict(ev=.10, con=.16, black=.05, white=.97, sat=1.05, temp=-.058, tint=.004, sh=(240, .050), hi=(200, .012), fade=.05,
                  hues={RED: (8, 1.45, .04), SKIN: (-10, 1.4, .03), BLUE: (-20, 1.1, .02), GREEN: (24, .9, 0)}),
    # Black & white
    # Flat, long grey scale; darker reds.
    "d400": dict(mono=(.12, .58, .30), ev=.08, con=.02, black=.08, white=.95),
    # Classic, neutral.
    "mono": dict(mono=(.33, .57, .10), con=.24, black=.01),
    # Red filter: black skies, hard light.
    "mono-hc": dict(mono=(.70, .30, .00), ev=-.08, con=.44),
    "sepia": dict(mono=(.35, .55, .10), con=.16, black=.06, white=.95, sh=(48, .055), hi=(80, .060)),
}

M1 = np.array([[.4122214708, .5363325363, .0514459929], [.2119034982, .6806995451, .1073969566], [.0883024619, .2817188376, .6299787005]])
M2 = np.array([[.2104542553, .7936177850, -.0040720468], [1.9779984951, -2.4285922050, .4505937099], [.0259040371, .7827717662, -.8086757660]])


def to_linear(v):
    return np.where(v <= .04045, v / 12.92, ((v + .055) / 1.055) ** 2.4)


def to_srgb(v):
    v = np.clip(v, 0, 1)
    return np.where(v <= .0031308, v * 12.92, 1.055 * v ** (1 / 2.4) - .055)


def lab_of(linear):
    return np.cbrt(linear @ M1.T) @ M2.T


def linear_of(lab):
    return (lab @ np.linalg.inv(M2).T) ** 3 @ np.linalg.inv(M1).T


def smooth(x, a, b):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def develop(rgb, look):
    """sRGB in 0..1 (..., 3) through one look."""
    get = look.get
    linear = to_linear(rgb)
    if get("mono"):
        linear = np.repeat(np.maximum(linear @ np.array(get("mono")), 0)[..., None], 3, -1)
    lab = lab_of(linear)
    L, a, b = np.clip(lab[..., 0], 0, 1), lab[..., 1], lab[..., 2]
    chroma, hue = np.hypot(a, b), np.degrees(np.arctan2(b, a)) % 360

    # Each hue range falls off over 45 degrees, and greys are left alone.
    coloured = smooth(chroma, .01, .08)
    turn, gain, light = 0., 1., 0.
    for centre, (dh, dc, dl) in get("hues", {}).items():
        w = np.exp(-((((hue - centre + 180) % 360 - 180) / 28) ** 2)) * coloured
        turn, gain, light = turn + w * dh, gain * (1 + w * (dc - 1)), light + w * dl * np.minimum(1, chroma / .15)
    hue, chroma, L = np.radians(hue + turn), chroma * gain * get("sat", 1), np.clip(L + light * 4 * L * (1 - L), 0, 1)

    L = L ** (2. ** (-.6 * get("ev", 0)))
    L = L + get("con", 0) * 4 * L * (1 - L) * (L - .5)
    black, white = get("black", 0), get("white", 1)
    L = black + (white - black) * L
    chroma = chroma * (1 - get("fade", 0) * smooth(L, .72, 1))

    a, b = chroma * np.cos(hue), chroma * np.sin(hue)
    middle = 4 * L * (1 - L)  # tints fade out towards pure black and white
    shadows, highlights = (1 - smooth(L, .15, .65)) * np.minimum(1, L / .15), smooth(L, .45, .9) * np.minimum(1, (1 - L) / .12 + .25)
    for (h, strength), w in ((get("sh", (0, 0)), shadows), (get("hi", (0, 0)), highlights)):
        a, b = a + w * strength * np.cos(np.radians(h)), b + w * strength * np.sin(np.radians(h))
    a, b = a + middle * (get("temp", 0) * .35 + get("tint", 0)), b + middle * (get("temp", 0) - get("tint", 0) * .3)

    # Strong colours ease into the edge of sRGB instead of piling up on it: same hue, same lightness.
    chroma = np.hypot(a, b) + 1e-9
    ua, ub = a / chroma, b / chroma
    lo, hi = np.zeros_like(L), np.full_like(L, .5)
    for _ in range(18):
        mid = (lo + hi) / 2
        rgb = linear_of(np.stack([L, ua * mid, ub * mid], -1))
        ok = np.all((rgb >= -1e-4) & (rgb <= 1.0001), -1)
        lo, hi = np.where(ok, mid, lo), np.where(ok, hi, mid)
    edge = np.maximum(lo, 1e-6)
    t = chroma / edge
    t = np.where(t < KNEE, t, KNEE + (1 - KNEE) * (1 - np.exp(-(t - KNEE) / (1 - KNEE))))
    return to_srgb(linear_of(np.stack([L, ua * t * edge, ub * t * edge], -1)))


def strip(look):
    axis = np.linspace(0, 1, N)
    g, b, r = np.meshgrid(axis, axis, axis, indexing="ij")  # rows are g, then blue blocks, then r
    out = develop(np.stack([r, g, b], -1), look)
    return Image.fromarray(np.rint(out.reshape(N, N * N, 3) * 255).astype(np.uint8))


if __name__ == "__main__":
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "assets" / "luts"
    out.mkdir(parents=True, exist_ok=True)
    for name, look in LOOKS.items():
        strip(look).save(out / f"{name}.png", optimize=True)
    print(f"{len(LOOKS)} looks -> {out}")
