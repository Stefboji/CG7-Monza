"""Copy the SC20 wheel textures next to models/sc20/sc20_wheel.obj with the names the export
script wrote into the .mtl, downscaled to 1024 px (the 4K carbon texture is not needed for a wheel).

    python tools/prepare_textures.py "C:/Users/Stefan/Downloads/free-wheels-lamborghini-sc20-sdc/textures"
"""
import os
import sys
from PIL import Image

src = sys.argv[1]
dst = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "models", "sc20")
files = {
    "Fabric004_4K_Colorcopie.jpeg": "sc20_carbon.jpg",
    "lamborghini_logo.jpeg": "sc20_logo.jpg",
    "WheelsGT_texture.png": "sc20_tyre_text.png",
}
os.makedirs(dst, exist_ok=True)
for s, d in files.items():
    im = Image.open(os.path.join(src, s))
    im.thumbnail((1024, 1024))
    im = im.convert("RGB")
    im.save(os.path.join(dst, d), quality=92)
    print(f"{s} -> {d} {im.size}")
