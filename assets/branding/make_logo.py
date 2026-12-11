"""Renders the GWR SAK logo (Swiss-army-knife motif) to logo.png and app.ico. Run: python make_logo.py"""
import math, os
from PIL import Image, ImageDraw, ImageFilter

S = 1024  # supersampled canvas; design grid is 256
k = S / 256.0
here = os.path.dirname(os.path.abspath(__file__))

def P(x, y): return (x * k, y * k)

img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

# background: rounded square with vertical gradient
bg = Image.new("RGBA", (S, S))
bd = ImageDraw.Draw(bg)
top, bot = (34, 48, 72), (14, 20, 32)
for y in range(S):
    t = y / (S - 1)
    bd.line([(0, y), (S, y)], fill=tuple(int(top[i] + (bot[i] - top[i]) * t) for i in range(3)) + (255,))
mask = Image.new("L", (S, S), 0)
ImageDraw.Draw(mask).rounded_rectangle([0, 0, S - 1, S - 1], radius=int(52 * k), fill=255)
img.paste(bg, (0, 0), mask)

d = ImageDraw.Draw(img)
pivot = (70, 176)
SILVER, SILVER_D = (226, 232, 240, 255), (150, 162, 180, 255)

def tool(angle_deg, length, width, tip):
    a = math.radians(angle_deg)
    ux, uy = math.cos(a), -math.sin(a)      # direction (up is negative y)
    nx, ny = -uy, ux
    w = width / 2
    def pt(l, off): return P(pivot[0] + ux * l + nx * off, pivot[1] + uy * l + ny * off)
    if tip == "blade":
        poly = [pt(0, -w), pt(length * 0.62, -w), pt(length, -w * 0.15), pt(length * 0.62, w), pt(0, w)]
    elif tip == "driver":
        poly = [pt(0, -w), pt(length * 0.78, -w * 0.55), pt(length, -w * 0.55), pt(length, w * 0.55), pt(length * 0.78, w * 0.55), pt(0, w)]
    else:  # opener: rounded hook head
        poly = [pt(0, -w), pt(length * 0.7, -w), pt(length, -w * 0.4), pt(length, w * 0.9), pt(length * 0.7, w * 0.9), pt(0, w)]
    d.polygon(poly, fill=SILVER_D)
    inner = [(pivot[0] * k + (x - pivot[0] * k) * 0.82 + 0, pivot[1] * k + (y - pivot[1] * k) * 0.82) for x, y in poly]
    d.polygon(inner, fill=SILVER)

tool(84, 150, 30, "blade")
tool(52, 128, 26, "driver")
tool(22, 112, 28, "opener")

# knife body (amber), with highlight and pivot pin
body = [44, 160, 214, 214]
d.rounded_rectangle([c * k for c in body], radius=int(24 * k), fill=(228, 168, 52, 255))
d.rounded_rectangle([c * k for c in (44, 160, 214, 180)], radius=int(20 * k), fill=(244, 196, 96, 255))
d.rounded_rectangle([c * k for c in (44, 160, 214, 214)], radius=int(24 * k), outline=(150, 100, 20, 255), width=int(4 * k))
d.ellipse([c * k for c in (pivot[0] - 11, pivot[1] - 11 + 6, pivot[0] + 11, pivot[1] + 11 + 6)], fill=(60, 44, 20, 255))
d.ellipse([c * k for c in (pivot[0] - 5, pivot[1] - 5 + 6, pivot[0] + 5, pivot[1] + 5 + 6)], fill=(200, 205, 214, 255))

out = img.resize((256, 256), Image.LANCZOS)
out.save(os.path.join(here, "logo.png"))
sizes = [16, 24, 32, 48, 64, 128, 256]
out.save(os.path.join(here, "app.ico"), format="ICO", sizes=[(s, s) for s in sizes])
print("ok")
