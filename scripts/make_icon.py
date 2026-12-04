"""Generates res/os1e.ico: the output analyzer's wave (#F3DFD2) on the app's terracotta."""
import math, os
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CREAM, CENTER, EDGE = (243, 223, 210), (201, 78, 48), (168, 57, 30)
SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]

def render(size):
    n = size * 8  # supersample
    grad = Image.radial_gradient("L").resize((n, n))
    bg = Image.composite(Image.new("RGB", (n, n), EDGE), Image.new("RGB", (n, n), CENTER), grad)
    d = ImageDraw.Draw(bg)
    r = n * (0.065 if size <= 32 else 0.034)  # heavier stroke stays legible when tiny
    for i in range(1601):
        t = i / 1600 * math.tau
        x = n / 2 + math.sin(t) * n * 0.36
        y = n / 2 + math.sin(2 * t) * n * 0.19
        d.ellipse((x - r, y - r, x + r, y + r), fill=CREAM)
    mask = Image.new("L", (n, n), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, n - 1, n - 1), radius=n * 0.22, fill=255)
    out = bg.convert("RGBA")
    out.putalpha(mask)
    return out.resize((size, size), Image.LANCZOS)

images = [render(s) for s in SIZES]
images[-1].save(os.path.join(ROOT, "res", "os1e.ico"), sizes=[(s, s) for s in SIZES],
                append_images=images[:-1])
