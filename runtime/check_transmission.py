# /// script
# dependencies = ["unicorn>=2,<3"]
# ///
"""Compare the PS1 gear selector against the archived reVC x64 instructions."""
import ctypes
import hashlib
from pathlib import Path
import struct
import subprocess
import tempfile

from unicorn import Uc, UC_ARCH_X86, UC_MODE_64
from unicorn.x86_const import UC_X86_REG_RCX, UC_X86_REG_RSP, UC_X86_REG_R8, UC_X86_REG_XMM1

root = Path(__file__).resolve().parents[1]
exe = next(root.parent.glob("gta*/GTA VC*/reVC_Release_win-amd64-librw_gl3_glfw-oal/reVC.exe"))
data = exe.read_bytes()
assert hashlib.sha256(data).hexdigest() == "28d8fed4a3211e359e57b09412ba2d26f66a5d0a1e0d6519613258b2dd17d4ab"
pe = struct.unpack_from("<I",data,0x3c)[0]
count = struct.unpack_from("<H",data,pe+6)[0]
optional = struct.unpack_from("<H",data,pe+20)[0]
base = struct.unpack_from("<Q",data,pe+48)[0]
cpu = Uc(UC_ARCH_X86,UC_MODE_64)
cpu.mem_map(base,0x900000)
for index in range(count):
    sec=pe+24+optional+index*40
    rva,size,offset=struct.unpack_from("<III",data,sec+12)
    cpu.mem_write(base+rva,data[offset:offset+size])
scratch=0x100000
cpu.mem_map(scratch,0x10000)
stop=scratch+0x8800

def call(rva):
    stack=scratch+0x8000
    cpu.mem_write(stack,struct.pack("<Q",stop))
    cpu.reg_write(UC_X86_REG_RSP,stack)
    cpu.reg_write(UC_X86_REG_RCX,scratch)
    cpu.emu_start(base+rva,stop,count=3000)

cpu.mem_write(scratch+0x4a,bytes([5]))
cpu.mem_write(scratch+0x50,struct.pack("<f",0.52))
cpu.mem_write(scratch+0x58,struct.pack("<f",-0.16))
call(0x23c0d0)
with tempfile.TemporaryDirectory() as tmp:
    path=Path(tmp)
    wrapper=path/"check.c"
    wrapper.write_text('#include "transmission.h"\nvoid init(void){init_gear_ratios(52,-16);}\n'
                       'int select_test(int g,int s){return select_gear(g,s);}\n'
                       'int threshold(int g,int down){return down?gears[g].down:gears[g].up;}')
    libpath=path/"check.dylib"
    subprocess.run(["cc","-shared","-fPIC","-I",str(root/"runtime"),str(wrapper),"-o",str(libpath)],check=True)
    lib=ctypes.CDLL(str(libpath))
    lib.init()
    cases=0
    for gear in range(6):
        _,up,down=struct.unpack("<fff",cpu.mem_read(scratch+12*gear,12))
        for flag,value in enumerate((up,down)):
            assert abs(lib.threshold(gear,flag)-value*100*256)<=2
        for speed in range(-16,53):
            cpu.mem_write(scratch+0x100,bytes([gear]))
            cpu.reg_write(UC_X86_REG_R8,scratch+0x100)
            cpu.reg_write(UC_X86_REG_XMM1,struct.unpack("<I",struct.pack("<f",speed/100))[0])
            call(0x23c090)
            actual=cpu.mem_read(scratch+0x100,1)[0]
            assert actual==lib.select_test(gear,speed),(gear,speed,actual)
            cases+=1
    print(f"Matched 12 shift thresholds within fixed-point tolerance and {cases} gear decisions.")
