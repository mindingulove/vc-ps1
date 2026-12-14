"""Resident cutout textures shared by streamed vegetation pages."""
from pathlib import Path
FIRST_LEAF_TEXTURE = 32
LEAF_IMAGES = ("newtreeleaves128", "planta256", "yuka256", "plantb256", "foliage256",
               "plantc256", "fuzzyplant256", "newtreeleavesb128")

def leaf_id(path):
    path = Path(path)
    if path.parent.name == "generic" and path.stem in LEAF_IMAGES:
        return FIRST_LEAF_TEXTURE + LEAF_IMAGES.index(path.stem)
    return None

def is_foliage(name):
    return any(word in name.lower() for word in ("veg","bush","palm","shrub","tree","hedge","plant","fern"))
