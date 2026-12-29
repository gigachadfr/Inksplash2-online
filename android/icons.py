#!/usr/bin/env python3
"""icons.py: the app's pictures (res/drawable-nodpi) from the site's logo, a small drawing in flat colours, redrawn sharp at the
sizes Android wants. Run again only when the logo changes. Needs Pillow and numpy."""
import os
import numpy as np
from PIL import Image, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SITE = os.path.join(HERE, "../server/cmd/inksplash2-server/site/static")
OUT = os.path.join(HERE, "res/drawable-nodpi")
logo = np.asarray(Image.open(SITE + "/logo.png").convert("RGB")).astype(int)
cut = np.asarray(Image.open(SITE + "/splat.png").convert("RGBA").getchannel("A"))  # (the squid without what is behind it)
N = logo.shape[0]


def classes(rgb, colours):
    return np.argmin(((rgb[:, :, None, :] - np.array(colours)[None, None]) ** 2).sum(3), axis=2)


def sharp(index, count, size):
    """index (one number per pixel) at another size: each colour's shape smoothed, the strongest one wins"""
    big = size * 3
    best, who = np.full((big, big), -1.0), np.zeros((big, big), int)
    for k in range(count):
        m = Image.fromarray(((index == k) * 255).astype("uint8")).filter(ImageFilter.GaussianBlur(1.1)).resize((big, big), Image.BICUBIC)
        m = np.asarray(m.filter(ImageFilter.GaussianBlur(big / N * .8))).astype(float)
        who[m > best], best = k, np.maximum(best, m)
    return who


def paint(index, colours, size):
    rgba = np.array(colours, "uint8")[index]
    im = Image.fromarray(rgba, "RGBA").convert("RGBa").resize((size, size), Image.BOX)
    return im.convert("RGBA")


GREEN, BLACK, WHITE, NONE = (83, 252, 46, 255), (8, 8, 10, 255), (255, 255, 255, 255), (0, 0, 0, 0)
squid = classes(logo, [GREEN[:3], BLACK[:3], WHITE[:3]])
squid[cut < 128] = 3


def squid_at(size, part, colours):  # the squid, `part` of a transparent square, in its middle
    s = int(size * part)
    im = paint(sharp(squid, 4, s), colours, s)
    x0, y0, x1, y1 = im.getbbox()
    out = Image.new("RGBA", (size, size))
    out.alpha_composite(im.crop((x0, y0, x1, y1)), ((size - (x1 - x0)) // 2, (size - (y1 - y0)) // 2))
    return out


# behind it: the logo's own patches, kept where the squid is not, continued under it and around
PATCH = [(67, 67, 67), (255, 20, 240), (14, 20, 255), (255, 143, 15), (20, 230, 255)]
back = classes(logo, PATCH)
back[np.asarray(Image.fromarray(cut).filter(ImageFilter.MaxFilter(9))) > 20] = 0
pad = N // 4
wide = np.pad(back, pad, mode="edge")
size = 432
Image.fromarray(np.array(PATCH, "uint8")[sharp(wide, 5, size)]).resize((size, size), Image.BOX).save(OUT + "/icon_back.png", optimize=True)
squid_at(size, .60, [GREEN, BLACK, WHITE, NONE]).save(OUT + "/icon_front.png", optimize=True)
squid_at(size, .56, [WHITE, NONE, WHITE, NONE]).save(OUT + "/icon_mono.png", optimize=True)
squid_at(960, .50, [GREEN, BLACK, WHITE, NONE]).save(OUT + "/splash.png", optimize=True)
# the notifications' mark: the shape alone, Android colours it
squid_at(96, 1.0, [WHITE, NONE, WHITE, NONE]).save(OUT + "/note.png", optimize=True)
