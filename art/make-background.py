"""art/home-background-2.webp -> a 3840x2160 PNG (first argument), without the trademark sign.
Then: texconv -y -w 3840 -h 2160 -m 1 -f BC7_UNORM -dx10, as sce_sys/pic0.dds and pic1.dds."""
import io, os, sys
import numpy as np
from PIL import Image, ImageCms

im = Image.open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'home-background-2.webp'))
icc = im.info.get('icc_profile')
im = im.convert('RGB')
if icc:
    im = ImageCms.profileToProfile(im, ImageCms.ImageCmsProfile(io.BytesIO(icc)), ImageCms.createProfile('sRGB'))
a = np.asarray(im).astype(np.float32)
x0, y0, x1, y1 = 1191, 402, 1215, 416
top, bottom = a[y0 - 3:y0, x0:x1].mean(0), a[y1:y1 + 3, x0:x1].mean(0)
bottom[:6] = bottom[6:9].mean(0)  # not the corner of the last letter
t = ((np.arange(y1 - y0) + 1) / (y1 - y0 + 1))[:, None, None]
a[y0:y1, x0:x1] = top * (1 - t) + bottom * t + np.random.default_rng(1).normal(0, 0.8, (y1 - y0, x1 - x0, 3))
Image.fromarray(np.clip(a, 0, 255).astype(np.uint8)).resize((3840, 2160), Image.LANCZOS).save(sys.argv[1])
