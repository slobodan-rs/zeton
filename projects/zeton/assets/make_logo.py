# logo pngs, same proportions as in the app
import sys
from PIL import Image, ImageDraw, ImageFont, ImageFilter
out, fonts = sys.argv[1], sys.argv[2]
K = 8           # output px per app px
SS = 4          # supersampling
U = K * SS
r = 26 * U
brand = (0x7B, 0x5C, 0xFF)
def mix(a, b, t): return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))
cap = ImageFont.truetype(fonts + "/Montserrat-Black.otf", 24 * U)
rest = ImageFont.truetype(fonts + "/Montserrat-SemiBold.otf", 36 * U)

def render(ink, violet, name):
    pad = 4 * U
    restw = int(ImageDraw.Draw(Image.new("L", (1, 1))).textlength("eton", font=rest))
    Wd = pad + 2 * r + 6 * U + restw + pad
    Hd = pad + 2 * r + pad
    img = Image.new("RGBA", (Wd, Hd), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    cx, cy = pad + r, pad + r
    def circ(rr, col): d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], fill=col + (255,))
    circ(r, violet)
    circ(r - 4 * U, mix(violet, (0, 0, 0), .22))
    circ(r - 6 * U, violet)
    bb = d.textbbox((0, 0), "Ж", font=cap, anchor="ls")
    d.text((cx - (bb[0] + bb[2]) / 2, cy - (bb[1] + bb[3]) / 2), "Ж", font=cap, fill=(255, 255, 255, 255), anchor="ls")
    d.text((pad + 2 * r + 6 * U, cy + 12 * U), "eton", font=rest, fill=ink + (255,), anchor="ls")
    img = img.resize((Wd // SS, Hd // SS), Image.LANCZOS)
    img.save(out + "/" + name)
    print(name, img.size)

render((0x2D, 0x2D, 0x2D), brand, "logo-light.png")
render((0xFF, 0xFF, 0xFF), mix(brand, (255, 255, 255), .12), "logo-dark.png")

# token only
def token(size, violet, name):
    S = size * SS
    rr = S // 2
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    k = rr / r
    def circ(rad, col): d.ellipse([rr - rad, rr - rad, rr + rad, rr + rad], fill=col + (255,))
    circ(rr, violet)
    circ(rr - 4 * U * k, mix(violet, (0, 0, 0), .22))
    circ(rr - 6 * U * k, violet)
    f = ImageFont.truetype(fonts + "/Montserrat-Black.otf", int(24 * U * k))
    bb = d.textbbox((0, 0), "Ж", font=f, anchor="ls")
    d.text((rr - (bb[0] + bb[2]) / 2, rr - (bb[1] + bb[3]) / 2), "Ж", font=f, fill=(255, 255, 255, 255), anchor="ls")
    img = img.resize((size, size), Image.LANCZOS)
    img.save(out + "/" + name)
    print(name, img.size)

token(1024, brand, "token.png")

# hbmenu icon: 256x256 jpg, token on the dark page colour
icon = Image.new("RGB", (256, 256), (0x2D, 0x2D, 0x33))
t = Image.open(out + "/token.png").resize((200, 200), Image.LANCZOS)
icon.paste(t, (28, 28), t)
icon.save(out + "/../icon.jpg", quality=95)  # run as: make_logo.py assets romfs/fonts
print("icon.jpg", icon.size)
