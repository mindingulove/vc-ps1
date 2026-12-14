"""Convert the installed Vice City radio broadcasts to interleaved Mode 2 Form 2 XA audio."""
from pathlib import Path
import subprocess
import sys
import numpy as np

out=Path(__file__).resolve().parents[1]/"build/disc"
stations=[("FLASH","FLASH FM"),("VROCK","V-ROCK"),("FEVER","FEVER 105"),("WAVE","WAVE 103"),("WILD","WILDSTYLE"),("EMOTION","EMOTION 98.3"),("ESPANT","ESPANTOSO"),("KCHAT","K-CHAT"),("VCPR","VCPR")]
unmask=bytes(i^0x22 for i in range(256))
# Half-rate mono XA carries 4032 samples per audio sector. At 1x CD speed
# sixteen channels fill the interval between sectors for a given channel.
import tempfile

def sound_groups(block):
    units = block.astype(np.int32).reshape(-1, 8, 28)
    peak = np.maximum(1, np.abs(units).max(axis=2))
    shift = np.clip(12 - np.ceil(np.log2(peak / 7)), 0, 12).astype(np.int32)
    step = (1 << (12 - shift))[:, :, None]
    codes = (np.clip((units + step // 2) // step, -8, 7).astype(np.uint8) & 15)
    groups = np.empty((len(units), 128), dtype=np.uint8)
    groups[:, 4:12] = shift
    groups[:, :4] = shift[:, :4]
    groups[:, 12:16] = shift[:, 4:]
    groups[:, 16:] = (codes[:, ::2] | (codes[:, 1::2] << 4)).transpose(0, 2, 1).reshape(-1, 112)
    return groups

entries = []
with tempfile.TemporaryFile(dir=out) as audio:
    for key, name in stations:
        mp3 = (Path(sys.argv[1]) / "Audio" / (key + ".adf")).read_bytes().translate(unmask)
        pcm = subprocess.run(["ffmpeg", "-loglevel", "error", "-i", "pipe:0", "-ac", "1",
                              "-ar", "18900", "-f", "s16le", "pipe:1"],
                             input=mp3, stdout=subprocess.PIPE, check=True).stdout
        samples = np.frombuffer(pcm, dtype="<i2")
        first = audio.tell() // 2304
        for i in range(0, len(samples), 4032 * 128):
            block = samples[i:i + 4032 * 128]
            audio.write(sound_groups(np.pad(block, (0, -len(block) % 4032))).tobytes())
        entries.append((name, first, audio.tell() // 2304 - first))
        print(name, entries[-1][2], "XA sectors", flush=True)
    rows = (audio.tell() // 2304 + 15) // 16
    audio.truncate(rows * 16 * 2304)
    data = np.memmap(audio, dtype=np.uint8, mode="r", shape=(16, rows, 2304))
    with (out / "radio.xa.tmp").open("wb") as stream:
        for row in range(0, rows, 128):
            chunk = data[:, row:row + 128].transpose(1, 0, 2)
            sectors = np.zeros((*chunk.shape[:2], 2336), dtype=np.uint8)
            sectors[:, :, 0] = 1
            sectors[:, :, 1] = np.arange(16)
            sectors[:, :, 2:4] = [0x64, 0x04]
            sectors[:, :, 4:8] = sectors[:, :, :4]
            sectors[:, :, 8:2312] = chunk
            stream.write(sectors.tobytes())
    (out / "radio.xa.tmp").replace(out / "radio.xa")
with (out / "radio_data.h").open("w") as header:
    print(f"#define XA_ROWS {rows}", file=header)
    print("static const struct {const char *name;int first,count;} stations[]={", file=header)
    for name, first, count in entries:
        print(f'{{"{name}",{first},{count}}},', file=header)
    print("};", file=header)
