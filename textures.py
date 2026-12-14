# /// script
# dependencies = ["Pillow>=10,<13"]
# ///
"""Convert a PC TXD or single image into a directory of downsized RGBA PNGs."""
import argparse
from pathlib import Path
import re
import sys
import tempfile

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent / ".deps" / "DragonFF"))


def images(source):
    if source.suffix.lower() != ".txd":
        with Image.open(source) as img:
            yield source.stem, img.convert("RGBA")
        return
    from gtaLib.txd import txd
    dictionary = txd()
    dictionary.load_file(str(source))
    for tex in dictionary.native_textures:
        yield tex.name, Image.frombytes("RGBA", (tex.width, tex.height), bytes(tex.to_rgba(0)))
    for tex, levels in zip(dictionary.textures, dictionary.images):
        img = levels[0]
        yield tex.name, Image.frombytes("RGBA", (img.width, img.height), bytes(img.to_rgba()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--size", type=int, default=64, help="Maximum width or height")
    args = parser.parse_args()
    if args.size < 1 or args.output.exists():
        parser.error("Choose a positive size and a new output directory.")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.parent) as staging:
        out = Path(staging) / "images"
        out.mkdir()
        for name, img in images(args.source):
            filename = re.sub(r"[^\w .-]", "_", name) + ".png"
            path = out / filename
            if path.exists():
                raise ValueError(f"Duplicate output name: {filename}")
            before = img.size
            img.thumbnail((args.size, args.size), Image.Resampling.LANCZOS)
            img.save(path)
            print(f"{name}: {before} -> {img.size}")
        if not any(out.iterdir()):
            raise ValueError("No supported textures found.")
        out.rename(args.output)


if __name__ == "__main__":
    main()
