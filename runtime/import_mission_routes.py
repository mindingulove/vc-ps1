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
    def thread_rows(name):
        return next(list(decode(block,operand_spec())) for _,block in mission_blocks(data)
                    if b"\xa4\x03"+name.encode()+b"\0" in block)
    jury=thread_rows("LAWYER3")
    riot=thread_rows("LAWYER4")
    def spawned_cars(thread,model):
        return [tuple(value for kind,value in args[1:4]) for _,op,args in thread
                if op==0xa5 and args[0][1]==model]
    def reward_for(thread):
        value,=[args[1][1] for _,op,args in thread if op==0x109]
        return value
    factory=next(tuple(v[1] for v in args[:3]) for _,op,args in riot
                 if op==0x18a and all(isinstance(v,tuple) and v[0]==6 for v in args[:3]))
    rows += [(office,"JURY FURY - VISIT KEN"),(spawned_cars(jury,175)[0],"DAMAGE THE ADMIRAL"),
             (spawned_cars(jury,135)[0],"DAMAGE THE SENTINEL"),(office,"RIOT - VISIT KEN"),
             (tuple(next(args[1][1] for _,cmd,args in riot if cmd==5 and args[0]==(2,g)) for g in (396,400,404)),"PICK UP WORK CLOTHES"),(factory,"START A FIGHT AT THE FACTORY")]
    rows += [(pos,"DESTROY THE SPAND EXPRESS VAN") for pos in spawned_cars(riot,213)]
    if len(rows)!=23:raise ValueError("Unexpected lawyer mission objective count")
    swine = thread_rows("GENERL1")
    mall = thread_rows("COL2")
    def locations(thread, opcode, prefix=()):
        return [tuple(arg[1] for arg in args[len(prefix):len(prefix)+3])
                for _, cmd, args in thread if cmd == opcode and
                tuple(args[:len(prefix)]) == prefix and
                all(isinstance(arg, tuple) and arg[0] == 6
                    for arg in args[len(prefix):len(prefix)+3])]
    yacht = locations(swine, 0x55, ((2, 8),))[0]
    entrance, respray = locations(swine, 0x18a)
    street_target = locations(swine, 0xa1, ((2, 9004),))[0]
    courier = locations(mall, 0xa1, ((3, 0),))[0]
    delivery, = locations(mall, 0x18a)
    rows += [(yacht, "TREACHEROUS SWINE - MEET CORTEZ"),
             (entrance, "FIND GONZALEZ AT THE PENTHOUSE"),
             (street_target, "TAKE DOWN GONZALEZ"),
             (respray, "LOSE THE POLICE OR USE PAY N SPRAY"),
             (yacht, "MALL SHOOTOUT - MEET CORTEZ"),
             (courier, "MEET THE COURIER AT THE MALL"),
             (courier, "TAKE DOWN THE COURIER"),
             (courier, "PICK UP THE CHIPS"),
             (delivery, "RETURN THE CHIPS TO CORTEZ")]
    origin = (216.6577148, -1275.393677, 9.697433472)
    race = thread_rows("RACE")
    courses = []
    for idx, (_, op, args) in enumerate(race):
        if op != 4 or args[0] != (2, 29796) or args[1][1] <= 0:
            continue
        points = []
        count = args[1][1] + 1  # starting grid followed by numbered checkpoints
        for k in range(count):
            xyz = []
            for axis in range(3):
                _, cmd, operands = race[idx+1+k*3+axis]
                expected = (5,(2,30016+12*k+4*axis)) if k<109 else (7,(3,3*(k-109)+axis))
                if (cmd,operands[0]) != expected:
                    raise ValueError(f"Retail race checkpoint {k} axis {axis} changed: {cmd} {operands}")
                xyz.append(round((operands[1][1]-origin[axis])*64))
            points.append(xyz)
        courses.append(points)
    stakes = [args[1][1] for _,op,args in race if op == 0x109]
    if len(courses) != 6 or len(stakes) != 12:
        raise ValueError("Unexpected Sunshine Autos race table")
    garage = locations(race, 0x55, ((2, 8),))[0]
    # The main script installs seven for-sale pickups directly at game start.
    main_entry=0
    for _ in range(3):
        main_entry=struct.unpack_from("<I",data,main_entry+3)[0]
    main_end=next(mission_blocks(data))[0]
    values={}
    houses=[]
    for _,opcode,args in decode(data[main_entry:main_end],operand_spec()):
        if opcode in (4,5) and args[1][0] in (1,4,5,6):
            values[args[0]]=args[1][1]
        if opcode==0x518:
            xyz=[round((values[arg]-base)*64) for arg,base in zip(args[:3],origin)]
            houses.append((*xyz,values[args[3]]))
    if len(houses)!=7:raise ValueError("Unexpected safehouse purchase table")
    with (root / "build/disc/mission_routes.h").open("w") as out:
        print("static const int race_garage[]={%d,%d,%d};"%tuple(
            round((v-o)*64) for v,o in zip(garage,origin)),file=out)
        print("static const int race_points[][3]={",file=out)
        for course in courses:
            for xyz in course:
                print("    {%d,%d,%d},"%tuple(xyz),file=out)
        print("};",file=out)
        print("static const struct StreetRace {int start,count,fee,prize;} street_races[]={",file=out)
        start_index=0
        for course,fee,prize in zip(courses,stakes[:6],stakes[6:]):
            print("    {%d,%d,%d,%d},"%(start_index,len(course),-fee,prize),file=out)
            start_index+=len(course)
        print("};",file=out)
        workers=[tuple(v[1] for v in args[2:5]) for _,cmd,args in riot
                 if cmd==0x9a and args[1][1] in (112,113)]
        if len(workers)<4:raise ValueError("Missing factory workers")
        print("static const int factory_workers[][3]={",file=out)
        for pos in workers[:4]:
            print("    {%d,%d,%d},"%tuple(round((v-o)*64) for v,o in zip(pos,origin)),file=out)
        print("};",file=out)
        print("static const struct Safehouse {int x,y,z,price;} safehouses[]={", file=out)
        for house in houses:print("    {%d,%d,%d,%d},"%house,file=out)
        print("};",file=out)
        x,y,z = (round((v-o)*64) for v,o in zip(start,origin))
        print(f"enum {{ INTRO_X={x}, INTRO_Y={y}, INTRO_Z={z} }};", file=out)
        print("static const struct MissionStop {int x,y,z; const char *text;} mission_stops[]={", file=out)
        for position, text in rows:
            x, y, z = (round((v-o)*64) for v, o in zip(position, origin))
            print(f'    {{{x},{y},{z},"{text}"}},', file=out)
        print(f"}};\nenum {{ PARTY_REWARD={reward[0]}, BRAWL_REWARD={brawl_reward}, JURY_REWARD={reward_for(jury)}, RIOT_REWARD={reward_for(riot)}, SWINE_REWARD={reward_for(swine)}, MALL_REWARD={reward_for(mall)} }};", file=out)


if __name__ == "__main__":
    export()
