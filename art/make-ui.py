"""Makes assets/ui/* and assets/avatars.jpg from the owner's three screen designs (art/ui-*.webp).

What never changes (logos, headings, props, frames) is kept; names, codes, people and buttons are
taken out here and drawn by the app. All positions are in the pictures' own 1672x941 pixels.
"""
import io, os
import cv2, numpy as np
from PIL import Image, ImageCms

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
K = 1920 / 1672
u = lambda v: round(v * K)
rng = np.random.default_rng(1)


def load(name):
    im = Image.open(f'art/{name}')
    icc = im.info.get('icc_profile')
    im = im.convert('RGB')
    if icc:
        im = ImageCms.profileToProfile(im, ImageCms.ImageCmsProfile(io.BytesIO(icc)), ImageCms.createProfile('sRGB'))
    return np.asarray(im).astype(np.float32)


def clear(a, x0, y0, x1, y1, dim=1.0):
    """Fills a box smoothly from the colours around it."""
    pad = 3
    X0, Y0, X1, Y1 = max(x0 - pad, 0), max(y0 - pad, 0), min(x1 + pad, a.shape[1]), min(y1 + pad, a.shape[0])
    part = cv2.GaussianBlur(a, (0, 0), 1.5)[Y0:Y1, X0:X1].copy()
    known = np.ones(part.shape[:2], bool)
    known[y0 - Y0:y1 - Y0, x0 - X0:x1 - X0] = False
    # Coarse to fine, so that large boxes settle too.
    out = None
    for level in (32, 16, 8, 4, 2, 1):
        h, w = max(part.shape[0] // level, 3), max(part.shape[1] // level, 3)
        k = cv2.resize(known.astype(np.float32), (w, h), interpolation=cv2.INTER_AREA)
        v = cv2.resize(part * known[..., None], (w, h), interpolation=cv2.INTER_AREA) / np.maximum(k, 1e-4)[..., None]
        fixed = k > 0.05
        out = np.full_like(v, v[fixed].mean(0)) if out is None else cv2.resize(out, (w, h), interpolation=cv2.INTER_LINEAR)
        for _ in range(600 if level > 2 else 60):
            out[fixed] = v[fixed]
            p = np.pad(out, ((1, 1), (1, 1), (0, 0)), mode='edge')
            out = (p[:-2, 1:-1] + p[2:, 1:-1] + p[1:-1, :-2] + p[1:-1, 2:]) / 4
    box = out[y0 - Y0:y1 - Y0, x0 - X0:x1 - X0]
    if dim < 1:  # darker towards the middle, as in the designs
        h, w = box.shape[:2]
        gy, gx = np.minimum(np.arange(h), np.arange(h)[::-1]), np.minimum(np.arange(w), np.arange(w)[::-1])
        deep = np.clip(np.minimum(gy[:, None], gx[None]) / 60, 0, 1)[..., None]
        box = box * (1 - (1 - dim) * deep * deep * (3 - 2 * deep))
    a[y0:y1, x0:x1] = box + rng.normal(0, 0.7, box.shape)


def scaled(a, w, h, sharp=0.35):
    b = np.asarray(Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).resize((w, h), Image.LANCZOS)).astype(np.float32)
    return np.clip(b + sharp * (b - cv2.GaussianBlur(b, (0, 0), 1.2)), 0, 255)


def save(a, name, q=90):
    Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).save(f'assets/{name}', quality=q, subsampling=0, optimize=True)
    print(name, a.shape[1], a.shape[0], os.path.getsize(f'assets/{name}') // 1024, 'KB')


home, lobby, prof = load('ui-home.webp'), load('ui-lobby.webp'), load('ui-profile.webp')

# The name carries no trademark sign: covered with the plain dark just right of it.
for pic, (x0, y0, x1, y1) in ((home, (706, 38, 732, 54)), (lobby, (826, 38, 848, 53)), (prof, (561, 19, 586, 35))):
    plain = np.median(pic[y0:y1, x1 + 2:x1 + 14], axis=1, keepdims=True)
    pic[y0:y1, x0:x1] = plain + rng.normal(0, 0.7, (y1 - y0, x1 - x0, 3))

# ---- home: the cards on their own, and the page without them
for name, (x0, y0, x1, y1), size, i in (('card0', (69, 197, 638, 707), (653, 586), 9),
                                        ('card1', (666, 219, 1140, 695), (583, 586), 4),
                                        ('card2', (1168, 219, 1621, 695), (558, 586), 4)):
    save(scaled(home[y0 + i:y1 - i, x0 + i:x1 - i], *size), f'ui/{name}.jpg', 92)
save(scaled(home[421:493, 1451:1523], 92, 92), 'ui/gear.jpg', 92)
page = home.copy()
for box in ((44, 172, 1640, 736), (1318, 28, 1622, 122), (60, 830, 335, 886), (1335, 830, 1602, 886)):
    clear(page, *box)
save(scaled(page, 1920, 1080), 'ui/home.jpg')
clear(page, 66, 26, 748, 132)
calm = cv2.GaussianBlur(page, (0, 0), 9) * 0.62
save(scaled(calm + rng.normal(0, 0.8, calm.shape), 1920, 1080, 0), 'ui/back.jpg')

# ---- lobby
page = lobby.copy()
for box in ((330, 273, 884, 303), (212, 320, 1148, 778, 0.5), (1472, 260, 1534, 308), (1196, 322, 1626, 740, 0.6), (90, 849, 945, 908)):
    clear(page, *box)
save(scaled(page, 1920, 1080), 'ui/lobby.jpg')

# ---- profile
page = prof.copy()
for box in ((1360, 22, 1630, 98), (572, 254, 1648, 806, 0.6), (76, 850, 1055, 910)):
    clear(page, *box)
fox = prof.copy()
clear(fox, 124, 704, 520, 772)
save(scaled(fox[276:789, 75:548], u(473), u(513)), 'ui/portrait.jpg', 92)
yy, xx = np.mgrid[0:941, 0:1672].astype(np.float32)
# How far inside the card's rounded edge, for a soft join.
qx, qy = np.abs(xx - 311.5) - (242 - 34), np.abs(yy - 532.5) - (262 - 34)
into = 34 - np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) - np.minimum(np.maximum(qx, qy), 0)
join = np.clip((into - 1) / 3, 0, 1)[..., None]
g = np.clip(((xx - 69) / 485 + (yy - 270) / 525) / 2, 0, 1)[..., None]
page = page * (1 - join) + join * ((1 - g) * np.array([10, 26, 84]) + g * np.array([64, 12, 66]))
d = np.hypot(xx - 312, yy - 484)
t = np.clip(((xx - 312) + (yy - 484)) / 300 + 0.5, 0, 1)[..., None]
tint = (1 - t) * np.array([40, 130, 255]) + t * np.array([230, 60, 230])
light = np.exp(-np.abs(d - 156) / np.where(d > 156, 22, 14)) * 0.75
inside = np.clip(into / 6, 0, 1)
page += (tint * (light * inside)[..., None])
save(scaled(page, 1920, 1080), 'ui/profile.jpg')

# ---- the new avatars: as tiles, and as squares after the first 24
cols = [(638, 783), (802, 946), (964, 1107), (1124, 1267), (1284, 1426), (1443, 1584)]
rows = [(352, 482), (497, 617), (632, 752)]
tiles = np.zeros((3 * 138, 6 * 166, 3), np.float32)
sheet = np.zeros((7 * 192, 6 * 192, 3), np.float32)
sheet[:768] = np.asarray(Image.open('art/avatars-first.jpg').convert('RGB'))
for n in range(18):
    (x0, x1), (y0, y1) = cols[n % 6], rows[n // 6]
    m = 4
    if n == 0:  # the fox is there in large
        tile, square = fox[290:651, 92:526], fox[284:692, 108:516]
    else:
        tile = prof[y0 + m:y1 - m, x0 + m:x1 - m]
        side, cx = y1 - y0 - 2 * m, (x0 + x1) // 2
        square = prof[y0 + m:y1 - m, cx - side // 2:cx - side // 2 + side]
    ty, tx, sy, sx = n // 6 * 138, n % 6 * 166, 768 + n // 6 * 192, n % 6 * 192
    tiles[ty:ty + 138, tx:tx + 166] = scaled(tile, 166, 138, 0.3)
    sheet[sy:sy + 192, sx:sx + 192] = scaled(square, 192, 192, 0.6)
save(tiles, 'ui/tiles.jpg', 92)
save(sheet, 'avatars.jpg', 90)

# ---- icons, as light on black: 64x64 each, in the order of `enum Icon` in the app
icons = [(lobby, 612, 346, 653, 381), (lobby, 612, 480, 653, 519), (lobby, 622, 589, 656, 622),
         (lobby, 311, 653, 334, 685), (lobby, 614, 715, 655, 751), (lobby, 922, 715, 960, 751),
         (prof, 688, 275, 718, 306), (prof, 929, 277, 969, 307), (prof, 1157, 276, 1192, 307),
         (prof, 1391, 276, 1423, 307), (prof, 470, 721, 502, 753), (lobby, 1305, 356, 1336, 384)]
strip = np.zeros((64, 64 * len(icons), 3), np.float32)
for n, (src, x0, y0, x1, y1) in enumerate(icons):
    g = src[y0:y1, x0:x1].min(2) if n != 11 else src[y0:y1, x0:x1].max(2)
    edge = np.concatenate([g[0], g[-1], g[:, 0], g[:, -1]])
    lo, hi = np.percentile(edge, 85) + 12, np.percentile(g, 98)
    g = np.clip((g - lo) / (hi - lo), 0, 1) * 255
    w, h = u(x1 - x0), u(y1 - y0)
    g = scaled(np.repeat(g[..., None], 3, 2), w, h, 0.4)
    strip[(64 - h) // 2:(64 - h) // 2 + h, n * 64 + (64 - w) // 2:n * 64 + (64 - w) // 2 + w] = g
save(strip, 'ui/icons.jpg', 95)
