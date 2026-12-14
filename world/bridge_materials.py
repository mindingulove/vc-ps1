from pathlib import Path


def north_beach_masonry(path):
    texture = Path(path)
    return texture.parent.name == "nbwbridge" and texture.stem in {"bigbrick", "newall10_seamless128"}
