#!/usr/bin/env python3
"""Valyuta ilovasi resurslarini yaratadi: res/icon.png va res/flags/*.png (soddalashtirilgan bayroqlar).
Natija omborga qo'shilgan; faqat rasmlarni o'zgartirmoqchi bo'lsangiz qayta ishga tushiring:
    python3 sdk/examples/valyuta/res_gen.py
"""
import math
import os

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.join(HERE, "res")
FONT = os.path.join(HERE, "..", "..", "..", "assets", "fonts", "Inter-SemiBold.otf")
S = 4  # silliq chetlar uchun katta o'lchamda chizib, keyin kichraytiramiz


def star(d, cx, cy, r, color, rot=-90, inner=0.38):
    pts = []
    for i in range(10):
        a = math.radians(rot + i * 36)
        rr = r if i % 2 == 0 else r * inner
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    d.polygon(pts, fill=color)


def flag(code, w=120, h=80):
    W, H = w * S, h * S
    im = Image.new("RGB", (W, H), "white")
    d = ImageDraw.Draw(im)
    if code == "usd":
        for i in range(13):
            d.rectangle([0, i * H / 13, W, (i + 1) * H / 13], fill="#b22234" if i % 2 == 0 else "white")
        cw, ch = W * 0.42, H * 7 / 13
        d.rectangle([0, 0, cw, ch], fill="#3c3b6e")
        for r in range(4):
            for c in range(5):
                star(d, cw * (c + 0.6) / 5.2, ch * (r + 0.6) / 4.2, H * 0.035, "white")
    elif code == "eur":
        d.rectangle([0, 0, W, H], fill="#003399")
        for i in range(12):
            a = math.radians(i * 30)
            star(d, W / 2 + H * 0.33 * math.cos(a), H / 2 + H * 0.33 * math.sin(a), H * 0.06, "#ffcc00")
    elif code == "rub":
        for i, c in enumerate(["white", "#0039a6", "#d52b1e"]):
            d.rectangle([0, i * H / 3, W, (i + 1) * H / 3], fill=c)
    elif code == "gbp":
        d.rectangle([0, 0, W, H], fill="#012169")
        d.line([0, 0, W, H], fill="white", width=int(H * 0.2))
        d.line([0, H, W, 0], fill="white", width=int(H * 0.2))
        d.line([0, 0, W, H], fill="#c8102e", width=int(H * 0.07))
        d.line([0, H, W, 0], fill="#c8102e", width=int(H * 0.07))
        d.rectangle([W / 2 - H * 0.17, 0, W / 2 + H * 0.17, H], fill="white")
        d.rectangle([0, H / 2 - H * 0.17, W, H / 2 + H * 0.17], fill="white")
        d.rectangle([W / 2 - H * 0.1, 0, W / 2 + H * 0.1, H], fill="#c8102e")
        d.rectangle([0, H / 2 - H * 0.1, W, H / 2 + H * 0.1], fill="#c8102e")
    elif code == "cny":
        d.rectangle([0, 0, W, H], fill="#de2910")
        star(d, W * 0.17, H * 0.3, H * 0.16, "#ffde00")
        for x, y in [(0.33, 0.12), (0.4, 0.22), (0.4, 0.36), (0.33, 0.46)]:
            star(d, W * x, H * y, H * 0.055, "#ffde00", rot=0)
    elif code == "kzt":
        d.rectangle([0, 0, W, H], fill="#00afca")
        cx, cy, r = W / 2, H * 0.45, H * 0.16
        for i in range(32):
            a = math.radians(i * 360 / 32)
            d.line([cx + r * 1.25 * math.cos(a), cy + r * 1.25 * math.sin(a),
                    cx + r * 1.75 * math.cos(a), cy + r * 1.75 * math.sin(a)], fill="#fec50c", width=int(H * 0.025))
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill="#fec50c")
        d.rectangle([W * 0.04, 0, W * 0.09, H], fill="#fec50c")
    elif code == "try":
        d.rectangle([0, 0, W, H], fill="#e30a17")
        r = H * 0.25
        d.ellipse([W * 0.36 - r, H / 2 - r, W * 0.36 + r, H / 2 + r], fill="white")
        r2 = H * 0.2
        d.ellipse([W * 0.41 - r2, H / 2 - r2, W * 0.41 + r2, H / 2 + r2], fill="#e30a17")
        star(d, W * 0.55, H / 2, H * 0.12, "white", rot=180)
    elif code == "jpy":
        r = H * 0.3
        d.ellipse([W / 2 - r, H / 2 - r, W / 2 + r, H / 2 + r], fill="#bc002d")
        d.rectangle([0, 0, W - 1, H - 1], outline="#dddddd", width=S)
    elif code == "chf":
        d.rectangle([0, 0, W, H], fill="#da291c")
        a, b = H * 0.12, H * 0.32
        d.rectangle([W / 2 - a, H / 2 - b, W / 2 + a, H / 2 + b], fill="white")
        d.rectangle([W / 2 - b, H / 2 - a, W / 2 + b, H / 2 + a], fill="white")
    elif code == "aed":
        for i, c in enumerate(["#00732f", "white", "black"]):
            d.rectangle([0, i * H / 3, W, (i + 1) * H / 3], fill=c)
        d.rectangle([0, 0, W * 0.26, H], fill="#ff0000")
    im = im.resize((w, h), Image.LANCZOS)
    im.save(os.path.join(RES, "flags", code + ".png"), optimize=True)


def icon(n=256):
    N = n * S
    im = Image.new("RGBA", (N, N))
    top, bot = (52, 195, 143), (15, 138, 100)
    for y in range(N):
        t = y / (N - 1)
        c = tuple(int(top[i] + (bot[i] - top[i]) * t) for i in range(3))
        ImageDraw.Draw(im).line([0, y, N, y], fill=c + (255,))
    # ikki tanga: orqadagisi xira (alohida qatlamda — shaffof piksel emas, aralashtirilgan rang), oldingisida "$"
    r = N * 0.25
    layer = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    ImageDraw.Draw(layer).ellipse([N * 0.42 - r, N * 0.36 - r, N * 0.42 + r, N * 0.36 + r], fill=(255, 255, 255, 110))
    im = Image.alpha_composite(im, layer)
    d = ImageDraw.Draw(im)
    d.ellipse([N * 0.56 - r, N * 0.6 - r, N * 0.56 + r, N * 0.6 + r], fill="white")
    f = ImageFont.truetype(FONT, int(N * 0.34))
    d.text((N * 0.56, N * 0.6), "$", font=f, fill=(15, 138, 100), anchor="mm")
    im.resize((n, n), Image.LANCZOS).save(os.path.join(RES, "icon.png"), optimize=True)


if __name__ == "__main__":
    os.makedirs(os.path.join(RES, "flags"), exist_ok=True)
    for c in ["usd", "eur", "rub", "gbp", "cny", "kzt", "try", "jpy", "chf", "aed"]:
        flag(c)
    icon()
    print("tayyor:", RES)
