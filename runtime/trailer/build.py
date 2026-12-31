"""Build a standalone director's cut using the local PS1 port and disc assets."""
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET
import os


root = Path(__file__).resolve().parents[2]
os.chdir(root)
out = Path("build/trailer")
out.mkdir(parents=True, exist_ok=True)
disc = Path("build/disc").resolve()
for source in ["libs", "license.dat"] + [f.attrib["source"] for f in ET.parse(disc/"disc.xml").iter("file") if f.attrib["source"] not in {"SYSTEM.CNF", "OCEAN.EXE"}]:
    dest = out/source
    if not dest.exists() and (disc/source).exists():
        dest.symlink_to(disc/source)

subprocess.run(["uv","run","--python","3.12","runtime/trailer/props.py"],check=True)
code = Path("runtime/main.c").read_text()
def replace(old, new):
    global code
    if code.count(old) != 1:
        raise RuntimeError(f"Expected one director insertion point for {old!r}")
    code = code.replace(old, new)
replace('#include "title_menu.h"', '#include "title_menu.h"\n#include "trailer/director.h"')
replace('run.x=28*UNIT; run.y=-28*UNIT; run.heading=135;', 'trailer_bike_pixels();run.x=28*UNIT; run.y=-28*UNIT; run.heading=135;')
replace('title_menu(&saved);', 'run.title_row=1;')
replace('building_eye_z=chassis_height/64;', 'trailer_position();\n        building_eye_z=chassis_height/64;')
replace('support_ceiling=(run.on_foot?', 'trailer_camera();heading=camera_heading;\n            support_ceiling=(run.on_foot?')
replace('if(!run.on_foot || (abs(run.player_x-run.x)<16*UNIT && abs(run.player_y-run.y)<16*UNIT)){','if(shot->subject==CAR){')
replace('if(movie_queue || (run.story_suit && suit_loaded!=run.story_suit)){play_story_movies(&frame);previous=last_buttons=read_buttons();}', '')
replace('objective=update_story(px,py);','objective="";')
replace('int buttons=read_buttons();','int buttons=0;')
replace('draw_city_map();','/* The trailer never opens the map. */')
replace('draw_trainer();','/* No interactive trainer in trailer mode. */')
replace('trainer_input(buttons,edge);','/* Automated camera owns input. */')
replace('map_input(buttons);','(void)buttons;')
replace('radio_tick(edge,map_open,urgent_ground);','trailer_music();')
replace('            prepare_parked_ground(run.on_foot?run.player_x:run.x,focus_y);',
        '            if(shot->subject==BOAT){trailer_prop();}else{\n            prepare_parked_ground(run.on_foot?run.player_x:run.x,focus_y);')
replace('            drive_checkpoint(19);','            }\n            drive_checkpoint(19);')
replace('street_fx(buttons);','street_fx(buttons);trailer_prop();')
replace('clock_tick((buttons&PAD_SELECT)?edge:0,frame);','clock_tick((buttons&PAD_SELECT)?edge:0,frame);trailer_color(frame);')
replace('SetDispMask(1);DrawOTag(order+ORDER_SIZE-1);','SetDispMask(1);DrawOTag(order+ORDER_SIZE-1);trailer_card(frame);')
a=code.index('            void *next=FntSort(order,hud_packets')
b=code.index('\n        }',code.index('ORIGINAL RIG REQUIRED',a))
code=code[:a]+'''            trailer_sky();
            if(trailer_time>=3260){
                void *p=FntSort(order,hud_packets,80,94,"GRAND THEFT AUTO");
                p=FntSort(order,p,116,110,"VICE CITY");
                FntSort(order,p,68,136,"PLAYSTATION  /  FAN CUT");
            }'''+code[b:]
(out/"main.c").write_text(code)
sdk=Path(".deps/sdk/PSn00bSDK-0.24-Linux")
llvm=Path(os.getenv("LLVM_BIN","/opt/homebrew/opt/llvm/bin"))
def run(*args):
    subprocess.run(args,check=True)
common=["--target=mipsel-none-elf","-march=mips1","-msoft-float","-mno-abicalls"]
run(llvm/"clang",*common,"-mabi=32","-fno-pic","-mno-check-zero-division","-G0","-ffunction-sections","-fdata-sections","-ffreestanding","-Oz","-mllvm","-inline-threshold=12","-mllvm","-disable-mips-delay-filler","-I"+str(sdk/"include/libpsn00b"),"-Iruntime","-Ibuild/trailer","-Ibuild/disc","-c",out/"main.c","-o",out/"main.o")
run(llvm/"clang",*common,"-c","runtime/project.S","-o",out/"project.o")
run("ld.lld","--gc-sections","-m","elf32ltsmip","-T",sdk/"lib/libpsn00b/ldscripts/exe.ld","-u","_start",out/"main.o",out/"project.o","-L"+str(out/"libs"),"--start-group",*["-l"+lib+"_exe_nogprel" for lib in ("psxpress","psxgpu","psxgte","psxcd","psxspu","psxetc","psxapi","c")],"--end-group","-o",out/"ocean.elf")
run(llvm/"llvm-objcopy","-O","binary",out/"ocean.elf",out/"ocean.raw")
os.environ.update(VC_COMPACT_DISC="1",VC_RUNTIME_ONLY="1")
run("python3","runtime/package.py",out)
tree=ET.parse(out/"disc.xml")
ET.SubElement(tree.find(".//directory_tree"), "file", name="BIKE.BIN", source="bike-pixels.bin")
tree.write(out/"disc.xml")
run("sh","runtime/package_disc.sh",out)
