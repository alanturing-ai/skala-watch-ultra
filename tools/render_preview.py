#!/usr/bin/env python3
"""Pixel-accurate 410x502 SKALA Watch Ultra UI preview renderer (Mac).

Renders Face 0 (Orange & Blue), SKALA Messenger list (with live real chats),
and Chat screen side-by-side so we NEVER guess layouts before flashing!
"""
import json
import urllib.request
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

W, H = 410, 502

FONT_CANDIDATES = [
    "/System/Library/Fonts/SFCompactRounded.ttf",
    "/System/Library/Fonts/SFNSRounded.ttf",
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/HelveticaNeue.ttc",
]

def load_font(size):
    for p in FONT_CANDIDATES:
        if Path(p).exists():
            try:
                return ImageFont.truetype(p, size)
            except Exception:
                pass
    return ImageFont.load_default()

F116 = load_font(124)
F30  = load_font(30)
F22  = load_font(22)
F16  = load_font(16)

def draw_watch_frame(canvas, x0, y0, title):
    d = ImageDraw.Draw(canvas)
    # Titanium bezel
    d.rounded_rectangle([x0 - 10, y0 - 10, x0 + W + 10, y0 + H + 10], radius=68, fill=(42, 42, 46), outline=(90, 90, 96), width=3)
    d.rounded_rectangle([x0, y0, x0 + W, y0 + H], radius=58, fill=(0, 0, 0))
    d.text((x0 + W // 2, y0 + H + 26), title, fill=(180, 180, 188), font=F16, anchor="mm")

def draw_face0(canvas, x0, y0, theme_accent, title):
    draw_watch_frame(canvas, x0, y0, title)
    d = ImageDraw.Draw(canvas)

    # Top seconds bar (340x6 at y=26)
    bx1, by1 = x0 + (W - 340) // 2, y0 + 26
    d.rounded_rectangle([bx1, by1, bx1 + 340, by1 + 6], radius=3, fill=(28, 28, 30))
    d.rounded_rectangle([bx1, by1, bx1 + int(340 * 42 / 59), by1 + 6], radius=3, fill=theme_accent)

    # Big clean time (no boxes!)
    d.text((x0 + W // 2, y0 + H // 2 - 102), "13", fill=theme_accent, font=F116, anchor="mm")
    d.text((x0 + W // 2, y0 + H // 2 + 22),  "40", fill=(255, 255, 255), font=F116, anchor="mm")

    # 3 bottom circles (92x92, y = H - 24 - 92 = 386)
    cy = y0 + H - 24 - 46
    xs = [x0 + 28 + 46, x0 + W // 2, x0 + W - 28 - 46]
    for cx in xs:
        d.ellipse([cx - 46, cy - 46, cx + 46, cy + 46], fill=(28, 28, 30))

    # Left: Messenger bubble icon
    cx = xs[0]
    d.rounded_rectangle([cx - 20, cy - 16, cx + 20, cy + 12], radius=10, fill=(10, 132, 255))
    d.polygon([(cx - 12, cy + 10), (cx - 4, cy + 10), (cx - 16, cy + 20)], fill=(10, 132, 255))

    # Center: Music note
    cx = xs[1]
    d.text((cx, cy), "♪", fill=(255, 159, 10), font=F30, anchor="mm")

    # Right: Calendar "СР" / "2"
    cx = xs[2]
    d.text((cx, cy - 18), "СР", fill=theme_accent, font=F16, anchor="mm")
    d.text((cx, cy + 12), "2", fill=(255, 255, 255), font=F30, anchor="mm")

def draw_messenger(canvas, x0, y0, chats):
    draw_watch_frame(canvas, x0, y0, "SKALA Messenger (Live)")
    d = ImageDraw.Draw(canvas)
    d.text((x0 + 24, y0 + 36), "SKALA ONLINE", fill=(48, 209, 88), font=F22, anchor="lm")
    d.rounded_rectangle([x0 + W - 124, y0 + 16, x0 + W - 16, y0 + 60], radius=22, fill=(28, 28, 30))
    d.text((x0 + W - 70, y0 + 38), "Синхр.", fill=(255, 255, 255), font=F16, anchor="mm")

    y = y0 + 82
    for c in chats[:4]:
        d.rounded_rectangle([x0 + 20, y, x0 + W - 20, y + 92], radius=24, fill=(28, 28, 30))
        d.text((x0 + 36, y + 26), c["name"][:22], fill=(255, 255, 255), font=F22, anchor="lm")
        d.text((x0 + 36, y + 62), c["preview"][:30], fill=(142, 142, 147), font=F16, anchor="lm")
        y += 104

def main():
    try:
        with urllib.request.urlopen("https://ai.skala.chat/watch/chats?limit=6", timeout=5) as r:
            chats = json.loads(r.read().decode("utf-8")).get("chats", [])
    except Exception:
        chats = [{"name": "Коломиец Мария", "preview": "Вы: ок"}, {"name": "Топленинов Юрий", "preview": "Вы: Баля"}]

    pad = 40
    total_w = pad * 4 + W * 3
    total_h = pad * 2 + H + 40
    img = Image.new("RGB", (total_w, total_h), (18, 18, 20))

    draw_face0(img, pad, pad, (255, 159, 10), "Face 0 — Рыжий (Default)")
    draw_face0(img, pad * 2 + W, pad, (10, 132, 255), "Face 0 — Синий (Tap)")
    draw_messenger(img, pad * 3 + W * 2, pad, chats)

    out = Path("/Users/danilasurikov/skala-watch-ultra/tools/preview_v12.png")
    img.save(out)
    print(f"SAVED: {out}")

if __name__ == "__main__":
    main()
