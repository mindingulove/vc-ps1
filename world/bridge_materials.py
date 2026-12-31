from pathlib import Path


def terrain_masonry(path):
    texture = Path(path)
    bank, material = texture.parent.name, texture.stem
    if material == "old_corugwal2_256":
        return bank in {"lh_roads", "lhjetty", "sjmh1haitiroad", "sjmroadhaitin", "odnroads", "starroad"}
    if material == "dt_bridge_thing":
        return bank in {"lh_roads", "dt_bridges"}
    return bank == "nbwbridge" and material in {"bigbrick", "newall10_seamless128"}
