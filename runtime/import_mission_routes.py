"""Extract the supported opening-story beats from the classic PC main.scm."""
from pathlib import Path
import re
import struct

from retail_path import retail_dir
from campaign import decode, mission_blocks, operand_spec


def script_thread(data, name):
    start = data.index(b"\xa4\x03" + name.encode() + b"\0")
    return data[start:data.index(b"\xa4\x03", start + 2)]


def coordinates(thread, instruction):
    # SCM immediate floats each have their own 06 type byte.
    pattern = re.escape(instruction) + rb"\x06(.{4})\x06(.{4})\x06(.{4})"
    return [tuple(struct.unpack("<f", field)[0] for field in row)
            for row in re.findall(pattern, thread, re.DOTALL)]


def export():
    root = Path(__file__).resolve().parents[1]
    data = (retail_dir(root, "vehicle-source") / "data/main.scm").read_bytes()
    player_position = bytes.fromhex("55 00 02 08 00")
    _, _, start = coordinates(script_thread(data, "INTRO"), player_position)
    hotel, = coordinates(script_thread(data, "HOTEL"), player_position)
    party = script_thread(data, "LAWYER1")
    office, tailor, marina, _ = coordinates(party, player_position)
    club, = coordinates(party, bytes.fromhex("a1 00 02 cc 20"))
    reward, = re.findall(rb"\x09\x01\x02\x08\x00\x04(.)\x18\x03LAW_1", party, re.DOTALL)
    rows = [
        (office, "MEET KEN AT HIS OFFICE"),
        (hotel, "GO TO OCEAN VIEW HOTEL"),
        (office, "THE PARTY - VISIT KEN"),
        (tailor, "VISIT RAFAELS"),
        (marina, "GO TO THE YACHT"),
        (club, "DRIVE TO POLE POSITION"),
    ]
    # Resolve original SCM commands by opcode and operand shape, independent of instruction offsets.
    _, code = next(block for block in mission_blocks(data) if b"\xa4\x03LAWYER2\0" in block[1])
    instructions = list(decode(code, operand_spec()))
    def coordinate(op, prefix):
        for _, command, args in instructions:
            if command & 0x7fff == op and args[:len(prefix)] == prefix:
                xyz = args[len(prefix):len(prefix)+3]
                if len(xyz)==3 and all(v[0]==6 for v in xyz):
                    return tuple(v[1] for v in xyz)
        raise ValueError(f"Missing LAWYER2 location for {op:04X}")
    malibu = coordinate(0xf6, [(2,8)])
    alley = coordinate(0x9a, [(4,5),(4,112)])
    lance_car = coordinate(0xa5, [(5,141)])
    gunshop = coordinate(0xf8, [(2,8)])
    brawl_reward, = [args[1][1] for _,op,args in instructions if op==0x109]
    rows += [(office,"BACK ALLEY BRAWL - VISIT KEN"),(malibu,"MEET KENT AT THE MALIBU"),
             (alley,"FIND THE CHEF IN THE ALLEY"),(alley,"DEFEAT THE CHEF"),
             (alley,"PICK UP THE PHONE"),(lance_car,"GET IN LANCES CAR"),
             (gunshop,"DRIVE LANCE TO AMMU-NATION"),(hotel,"RETURN TO OCEAN VIEW")]
    origin = (216.6577148, -1275.393677, 9.697433472)
    with (root / "build/disc/mission_routes.h").open("w") as out:
        x,y,z = (round((v-o)*64) for v,o in zip(start,origin))
        print(f"enum {{ INTRO_X={x}, INTRO_Y={y}, INTRO_Z={z} }};", file=out)
        print("static const struct MissionStop {int x,y,z; const char *text;} mission_stops[]={", file=out)
        for position, text in rows:
            x, y, z = (round((v-o)*64) for v, o in zip(position, origin))
            print(f'    {{{x},{y},{z},"{text}"}},', file=out)
        print(f"}};\nenum {{ PARTY_REWARD={reward[0]}, BRAWL_REWARD={brawl_reward} }};", file=out)


if __name__ == "__main__":
    export()
