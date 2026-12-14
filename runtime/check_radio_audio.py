"""Match the audible station against its disc timeline through the loading replay."""
from pathlib import Path
import numpy as np

out = Path(__file__).resolve().parents[1] / 'build/disc'
mix = np.fromfile(out / 'radio-driving.pcm', '<i2').reshape(-1, 2)[:, 0]
# Source export uses zero-predictor ADPCM. Decode enough of Flash FM for the replay.
blocks = np.fromfile(out / 'radio-stream.bin', 'u1', count=len(mix) // 28 * 16).reshape(-1, 16)
assert np.all(blocks[:, 0] <= 12)
units = np.empty((len(blocks), 28), dtype='i2')
units[:, ::2] = blocks[:, 2:] & 15
units[:, 1::2] = blocks[:, 2:] >> 4
source = (((units ^ 8) - 8) * (1 << (12 - blocks[:, :1].astype('i4')))).ravel()
pitch = (18900 * 4096 // 44100) / 4096
reference = np.diff(np.interp(np.arange(0, len(source)-1, pitch*8), np.arange(len(source)), source))
mix = np.diff(mix[::8].astype(float))
offsets = []
for t in np.arange(1, len(mix)*8/44100-.25, .5):
    start = int(t * 44100 / 8)
    window = mix[start:start+1100]
    lo = max(0, start-9000)
    section = reference[lo:start+6000]
    energy = np.convolve(section*section, np.ones(len(window)), 'valid')
    correlation = np.correlate(section, window, 'valid') / np.sqrt(np.maximum(1, energy*(window @ window)))
    best = correlation.argmax()
    if correlation[best] < .1:
        raise ValueError(f'Station inaudible at {t:.1f}s')
    offsets.append(lo + best - start)
if len(offsets)<24 or max(offsets)-min(offsets)>6:
    raise ValueError(f'Broadcast skipped or repeated during map loading: {offsets}')
print(f'Flash FM matched the disc timeline in {len(offsets)} half-second checks during the drive')
