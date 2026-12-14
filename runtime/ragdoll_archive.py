"""Read the classic ped.ifp supplied inside the Inventor LS version-3 PAK."""
import hashlib
import io
from pathlib import Path
import struct
import zlib


def read_animation_source(path):
    if path.is_dir():
        (path,) = path.rglob("*.pak")
    data = path.read_bytes()
    if data.startswith(b"ANPK"):
        return data
    magic, version, offset, size, digest = struct.unpack("<IIQQ20s", data[-44:])
    index = data[offset:offset + size]
    if (magic, version) != (0x5A6F12E1, 3) or hashlib.sha1(index).digest() != digest:
        raise ValueError("Expected an intact version-3 animation PAK")
    stream = io.BytesIO(index)

    def fields(fmt):
        return struct.unpack(fmt, stream.read(struct.calcsize(fmt)))

    def string():
        length, = fields("<i")
        if length < 0:
            return stream.read(-length * 2).decode("utf-16-le").rstrip("\0")
        return stream.read(length).decode("utf-8").rstrip("\0")

    string()  # Mount point
    count, = fields("<I")
    for _ in range(count):
        name = string()
        header = stream.tell()
        start, packed, length, codec, digest = fields("<QQQI20s")
        blocks = [fields("<QQ") for _ in range(fields("<I")[0])] if codec else []
        encrypted, _block_size = fields("<BI")
        if Path(name).name.lower() != "ped.ifp":
            continue
        if encrypted or codec not in (0, 1):
            raise ValueError("Unsupported animation compression")
        body = start + stream.tell() - header
        payload = data[body:body + packed]
        if hashlib.sha1(payload).digest() != digest:
            raise ValueError("Corrupt animation payload")
        result = b"".join(zlib.decompress(data[a:b]) for a, b in blocks) if codec else payload
        if len(result) != length or not result.startswith(b"ANPK"):
            raise ValueError("Incomplete pedestrian animation package")
        return result
    raise ValueError("PAK contains no ped.ifp")
