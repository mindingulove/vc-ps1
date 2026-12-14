"""Extract the ISO filesystem from the single PS1 Mode 2 data track."""
from pathlib import Path
import sys
import tempfile

folder = Path(sys.argv[1])
sync = b"\x00" + b"\xff" * 10 + b"\x00"
with (folder / "ocean.bin").open("rb") as source:
    with tempfile.NamedTemporaryFile(dir=folder, delete=False) as target:
        path = Path(target.name)
        try:
            while sector := source.read(2352):
                if len(sector) != 2352 or sector[:12] != sync or sector[15] != 2:
                    raise ValueError("Expected complete Mode 2 sectors")
                if sector[18] & 0x20 and any(sector[24:2348]):
                    raise ValueError("Populated XA Form 2 sector requires raw BIN/CUE")
                target.write(sector[24:2072])
        except BaseException:
            path.unlink()
            raise
path.replace(folder / "ocean.iso")
