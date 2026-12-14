"""Read classic VC mission boundaries and instructions from a local main.scm."""
import hashlib
import json
from pathlib import Path
import struct

from retail_path import retail_dir

ROOT = Path(__file__).resolve().parents[1]


def mission_blocks(data):
    cursor = 0
    for _ in range(2):
        if data[cursor:cursor+3] != b"\x02\x00\x01":
            raise ValueError("Invalid SCM segment jump")
        cursor = struct.unpack_from("<I", data, cursor+3)[0]
    if data[cursor:cursor+3] != b"\x02\x00\x01":
        raise ValueError("Missing mission directory")
    end = struct.unpack_from("<I", data, cursor+3)[0]
    main_size, largest, count = struct.unpack_from("<III", data, cursor+8)
    if count < 1 or cursor+20+4*count != end:
        raise ValueError("Invalid mission directory length")
    offsets = struct.unpack_from(f"<{count}I", data, cursor+20)
    if offsets[0] != main_size or main_size < end:
        raise ValueError("Invalid main script length")
    for index, (start, stop) in enumerate(zip(offsets, (*offsets[1:], len(data)))):
        if not 0 < stop-start <= largest or stop > len(data):
            raise ValueError(f"Invalid size for mission {index}")
        yield start, data[start:stop]


def operand_spec():
    # Operand layouts derived from Sanny Builder Library, VC desktop default commands,
    # revision 871aaf55ce3fe2cdaa8ed25029270bdefe5186e4.
    return {int(k,16):v for k,v in json.loads((ROOT/"runtime/scm_operands.json").read_text()).items()}


def decode(code, spec):
    cursor = 0
    while cursor < len(code):
        start = cursor
        value = struct.unpack_from("<H", code, cursor)[0]
        op = value & 0x7fff
        cursor += 2
        args = []
        for param in spec[op]:
            while True:
                if param == "s" or code[cursor] >= 32:
                    args.append(code[cursor:cursor+8].split(b"\0")[0].decode("cp1252"))
                    cursor += 8
                else:
                    kind = code[cursor]
                    cursor += 1
                    if param == "*" and not kind:
                        break
                    fmt = {1:"<i", 2:"<H", 3:"<H", 4:"<b", 5:"<h", 6:"<f"}.get(kind)
                    if fmt is None:
                        raise ValueError(f"Invalid operand {kind} in {op:04X} at {start}")
                    args.append((kind, struct.unpack_from(fmt, code, cursor)[0]))
                    cursor += struct.calcsize(fmt)
                if param != "*":
                    break
        if cursor > len(code):
            raise ValueError("Truncated instruction")
        yield start, value, args


def export():
    src = (retail_dir(ROOT, "vehicle-source") / "data/main.scm").read_bytes()
    spec = operand_spec()
    catalog = []
    for start, code in mission_blocks(src):
        rows = list(decode(code, spec))
        boundaries = {at for at, _, _ in rows}
        for at, op, args in rows:
            if op & 0x7fff in (0x0002, 0x004d, 0x0050):
                kind, target = args[0]
                if kind == 1 and target < 0 and -target not in boundaries:
                    raise ValueError(f"Invalid mission branch at {start+at}")
        name = next(args[0] for _, op, args in rows if op == 0x03a4)
        catalog.append(dict(name=name, offset=start, size=len(code), sha256=hashlib.sha256(code).hexdigest(),
                            instructions=len(rows), opcodes=sorted({f"{op&0x7fff:04X}" for _,op,_ in rows})))
    out = ROOT/"build/disc"
    (out/"campaign.scm").write_bytes(src)
    (out/"campaign.json").write_text(json.dumps(catalog,indent=2)+"\n")
    return catalog


if __name__ == "__main__":
    catalog=export()
    print(f"Decoded {sum(c['instructions'] for c in catalog)} instructions in {len(catalog)} mission blocks")
