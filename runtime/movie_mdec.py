"""Encode a 256x160 RGB picture for the PlayStation motion decoder."""
import struct
import lz4.block
import numpy as np
from numba import njit
from PIL import Image
from scipy.fft import dctn

# Default PlayStation inverse quantization matrix in raster order.
QUANT = np.array([
    [2,16,19,22,26,27,29,34], [16,16,22,24,27,29,34,37],
    [19,22,26,27,29,34,34,38], [22,22,26,27,29,34,37,40],
    [22,26,27,29,32,35,40,48], [26,27,29,32,35,40,48,58],
    [26,27,29,34,38,46,56,69], [27,29,35,38,46,56,69,83]], np.float32)
SCAN = [8*y+x for total in range(15)
        for y in (range(7,-1,-1) if total%2==0 else range(8))
        for x in [total-y] if 0<=x<8]
AUDIO_OFFSET = 8192-1344

@njit(cache=True)
def pack(coeff, scale):
    words=np.empty(coeff.size+2*len(coeff),np.uint16)
    n=0
    for block in coeff:
        words[n]=(scale<<10)|(int(round(block[0]))&1023)
        n+=1
        skipped=0
        for c in block[1:]:
            level=max(-512,min(511,int(round(c*8/scale))))
            if level:
                words[n]=(skipped<<10)|(level&1023)
                n+=1
                skipped=0
            else:
                skipped+=1
        words[n]=0xfe00
        n+=1
    return words[:n]

def encode(image):
    # Vertical macroblock strips allow direct 16-pixel-wide DMA uploads to VRAM.
    pix=np.asarray(Image.fromarray(image).convert("YCbCr"),np.float32)-128
    tiles=pix.reshape(10,16,16,16,3).transpose(2,0,1,3,4).reshape(-1,16,16,3)
    chroma=tiles[:,:,:,1:].reshape(-1,8,2,8,2,2).mean(axis=(2,4))
    y=tiles[:,:,:,0]
    blocks=np.stack((chroma[:,:,:,1],chroma[:,:,:,0],y[:,:8,:8],y[:,:8,8:],
                     y[:,8:,:8],y[:,8:,8:]),axis=1)
    coeff=(dctn(blocks,axes=(-2,-1),norm="ortho")/QUANT).reshape(-1,64)[:,SCAN]
    capacity=(AUDIO_OFFSET-4)//128*64
    for scale in (2,3,4,5,6,8,10,13,16,20,25,32,40,50,63):
        words=pack(coeff,scale)
        size=(len(words)+63)//64*128
        if size>32768:continue
        raw=words.astype("<u2").tobytes()+b"\x00\xfe"*((size-len(words)*2)//2)
        coded=lz4.block.compress(raw,store_size=False)
        if len(coded)+8<=AUDIO_OFFSET:
            return (struct.pack("<IHH",0x38150000|size//4,len(coded),0)+coded).ljust(AUDIO_OFFSET,b'\0')
    else:
        # Dense scenes can exceed the CD budget even at maximum quantization.
        # Retain DC and the strongest AC terms across the picture.
        ac=coeff[:,1:].copy()
        limit=capacity-2*len(coeff)
        keep=np.argpartition(abs(ac).ravel(),-limit)[-limit:]
        ac.flat[np.setdiff1d(np.arange(ac.size),keep)]=0
        coeff[:,1:]=ac
        words=pack(coeff,63)
    count=(len(words)+63)//64*64
    payload=np.full(count,0xfe00,'<u2')
    payload[:len(words)]=words
    return (struct.pack("<I",0x38000000|count//2)+payload.tobytes()).ljust(AUDIO_OFFSET,b'\0')
