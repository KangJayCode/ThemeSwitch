"""Generate the app and monochrome tray icons. Requires Pillow only at build time."""
from pathlib import Path
import math
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
ASSETS = ROOT / "assets"
ASSETS.mkdir(parents=True, exist_ok=True)
SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)


def symbol(kind, size, color):
    scale = 8
    s = size * scale
    image = Image.new("RGBA", (s, s))
    d = ImageDraw.Draw(image)
    def box(a):
        return tuple(round(x * s / 24) for x in a)
    width = max(1, round(s * 1.55 / 24))
    def line(a):
        points = box(a)
        d.line(points, fill=color, width=width)
        r = width / 2
        for x, y in (points[:2], points[2:]):
            d.ellipse((round(x-r), round(y-r), round(x+r), round(y+r)), fill=color)
    if kind == "sun":
        d.ellipse(box((7.25, 7.25, 16.75, 16.75)), outline=color, width=width)
        for angle in range(0, 360, 45):
            a = math.radians(angle)
            line((12 + 7.5*math.cos(a), 12 + 7.5*math.sin(a),
                  12 + 10*math.cos(a), 12 + 10*math.sin(a)))
    else:
        # A single crescent silhouette with an antialiased transparent cutout.
        d.ellipse(box((3.0, 2.2, 21.0, 20.2)), fill=color)
        d.ellipse(box((9.0, -1.7, 26.0, 15.3)), fill=(0, 0, 0, 0))
    return image.resize((size, size), Image.Resampling.LANCZOS)


for kind in ("sun", "moon"):
    for name, color in (("light", (250, 250, 250, 255)), ("dark", (28, 28, 28, 255))):
        images = [symbol(kind, size, color) for size in SIZES]
        images[-1].save(ASSETS / f"{kind}-{name}.ico", sizes=[(s, s) for s in SIZES],
                        append_images=images[:-1])

# The Explorer icon uses a restrained Windows 11 style rounded blue tile.
s = 1024
app = Image.new("RGBA", (s, s))
mask = Image.new("L", (s, s))
ImageDraw.Draw(mask).rounded_rectangle((32, 32, 992, 992), radius=220, fill=255)
gradient = Image.new("RGBA", (s, s))
pix = gradient.load()
for y in range(s):
    t = y / (s - 1)
    color = (round(54 - 29*t), round(145 - 57*t), round(244 - 35*t), 255)
    for x in range(s):
        pix[x, y] = color
app.paste(gradient, (0, 0), mask)
app.alpha_composite(symbol("moon", 740, (255, 255, 255, 255)), (142, 142))
app = app.resize((256, 256), Image.Resampling.LANCZOS)
app.save(ASSETS / "app.ico", sizes=[(s, s) for s in SIZES])

# A reviewable preview, distinct from the actual tiny tray images.
preview = Image.new("RGB", (1000, 420), "#f4f4f4")
d = ImageDraw.Draw(preview)
d.rounded_rectangle((510, 20, 980, 400), radius=28, fill="#202020")
d.rounded_rectangle((20, 20, 490, 400), radius=28, fill="#ffffff", outline="#dddddd", width=2)
font_path = Path("C:/Windows/Fonts/segoeui.ttf")
font = ImageFont.truetype(str(font_path), 28)
small = ImageFont.truetype(str(font_path), 22)
preview.paste(symbol("sun", 120, (28, 28, 28, 255)), (195, 88), symbol("sun", 120, (28, 28, 28, 255)))
preview.paste(symbol("moon", 120, (250, 250, 250, 255)), (685, 88), symbol("moon", 120, (250, 250, 250, 255)))
d.text((255, 260), "Light mode", font=font, fill="#202020", anchor="mm")
d.text((745, 260), "Dark mode", font=font, fill="#fafafa", anchor="mm")
d.text((255, 307), "Click to switch to dark", font=small, fill="#606060", anchor="mm")
d.text((745, 307), "Click to switch to light", font=small, fill="#bdbdbd", anchor="mm")
preview.save(ASSETS / "icon-preview.png")
print("Created 5 multi-resolution icon files and icon-preview.png")
