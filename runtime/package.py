"""Wrap a linked little-endian PS1 program in its BIOS loader header."""
from pathlib import Path
import os
import struct
import sys

out = Path(sys.argv[1])
license_file = out / "license.dat"
if license_file.exists() and license_file.stat().st_size != 12 * 2336:
    sys.exit(f"Supply {license_file} from the target region (12 raw XA sectors without sync/header)")
elf = (out / "ocean.elf").read_bytes()
entry, phoff = struct.unpack_from("<II", elf, 24)
phsize, phcount = struct.unpack_from("<HH", elf, 42)
for i in range(phcount):
    kind, _, address, _, _, size = struct.unpack_from("<6I", elf, phoff+i*phsize)
    if kind == 1 and address+size > 0x801fc000:
        sys.exit(f"Segment ends at {address+size:#x}, inside the reserved PS1 stack area")
raw = (out / "ocean.raw").read_bytes()
raw += bytes(-len(raw) % 2048)
header = bytearray(2048)
header[:8] = b"PS-X EXE"
struct.pack_into("<4I", header, 0x10, entry, 0, 0x80010000, len(raw))
struct.pack_into("<I", header, 0x30, 0x801fff00)
(out / "OCEAN.EXE").write_bytes(header + raw)
(out / "SYSTEM.CNF").write_bytes(b"BOOT = cdrom:\\OCEAN.EXE;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801fff00\r\n")
(out / "disc.xml").write_text(
    '<iso_project image_name="ocean.bin" cue_sheet="ocean.cue"><track type="data">'
    '<identifiers volume="OCEAN_DRIVE"/>'
    + ('<license file="license.dat"/>' if license_file.is_file() else '') + '<directory_tree>'
    '<file name="SYSTEM.CNF" source="SYSTEM.CNF"/><file name="OCEAN.EXE" source="OCEAN.EXE"/>'
    '<file name="NORTH.BIN" source="north-mesh.bin"/>'
    + ''.join(f'<file name="{name}" source="{src}"/>' for name,src in [
        ("CAMPAIGN.SCM","campaign.scm"),("STORY.BIN","story.bin"),("CARS.BIN","cars-drive.bin"),("MOTORS.BIN","MOTORS.BIN"),("SOUNDS.BIN","sounds.bin"),("PIXELS.BIN","pixels.bin"),("COMSOUND.BIN","combat.spu"),("COMBAT.BIN","combat-poses.raw"),("CITY.BIN","city-stream.bin"),("BLDFAR.BIN","BLDSTART.BIN"),("BLDNEAR.BIN","building-drive.bin"),("ARRIVALS.BIN","ARRIVALS.BIN"),("PATHS.IPL","PATHS.IPL"),("POSES.BIN","POSES.BIN"),
        ("PARTICLE.CFG","PARTICLE.CFG"),("PARTICLE.TXD","PARTICLE.TXD"),("TIMECYC.DAT","TIMECYC.DAT"),
        ("LIGHTS.JSN","lights.json")]+([] if os.environ.get("VC_RUNTIME_ONLY") == "1" else [
            ("ANIMS.BIN","ANIMS.BIN"),("ANIMIDX.JSN","animations.json"),
            ("ACTORS.BIN","ACTORS.BIN"),("ACTORIDX.JSN","actors.json")])) +
    ('' if os.environ.get("VC_COMPACT_DISC") == "1" else '<file name="RADIO.BIN" source="radio-stream.bin"/>') +
    '</directory_tree></track></iso_project>')
