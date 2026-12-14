# /// script
# dependencies=["pillow"]
# ///
from pathlib import Path
import json
from PIL import Image
w=Path(__file__).resolve().parents[1]/'build/world'
(w/'building-counts.txt').write_text('\n'.join(str(n) for _,n in json.loads((w/'near-building.json').read_text())))
with (w/'building-textures.raw').open('wb') as f:
    for p in json.loads((w/'city-images.json').read_text()):
        img=Image.open(p).convert('RGBA').resize((64,64),Image.Resampling.LANCZOS) if p else Image.new('RGBA',(64,64),'white')
        f.write(img.tobytes())
