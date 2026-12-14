"""Reframe the exported mono XA ADPCM units for buffered SPU playback."""
from pathlib import Path
import re
import numpy as np

out = Path(__file__).resolve().parents[1] / 'build/disc'
source = out / 'radio.xa'
index = out / 'radio_data.h'
bank = out / 'radio-stream.bin'
header = out / 'radio_stream.h'
if all(p.exists() and p.stat().st_mtime >= max(source.stat().st_mtime, index.stat().st_mtime,
       Path(__file__).stat().st_mtime) for p in (bank, header)):
    raise SystemExit

entries = re.findall(r'\{"([^"]+)",(\d+),(\d+)\}', index.read_text())
xa = np.memmap(source, dtype='u1', mode='r').reshape(-1, 16, 2336)
stations = []
with bank.with_suffix('.tmp').open('wb') as stream:
    for name, first, count in entries:
        start = stream.tell() // 2048
        for offset in range(0, int(count), 128):
            ids = int(first) + np.arange(offset, min(offset + 128, int(count)))
            groups = xa[ids % len(xa), ids // len(xa), 8:2312].reshape(-1, 128)
            packed = groups[:, 16:].reshape(-1, 28, 4).transpose(0, 2, 1)
            units = np.empty((len(groups), 8, 28), dtype='u1')
            units[:, ::2] = packed & 15
            units[:, 1::2] = packed >> 4
            blocks = np.zeros((len(groups), 8, 16), dtype='u1')
            blocks[:, :, 0] = groups[:, 4:12]
            blocks[:, :, 2:] = units[:, :, ::2] | (units[:, :, 1::2] << 4)
            stream.write(blocks.tobytes())
        # Chunk-aligned stations allow a single short CD read even at wrap.
        stream.write(bytes(-stream.tell() % 16384))
        stations.append((name, start, stream.tell() // 2048 - start))
if not stations:
    raise ValueError('Empty XA station index')
bank.with_suffix('.tmp').replace(bank)
header.write_text('static const struct {const char *name;int sector,sectors;} stations[]={\n' +
                  ''.join(f'{{"{name}",{start},{size}}},\n' for name,start,size in stations) + '};\n')
