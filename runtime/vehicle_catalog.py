"""Collect retail car definitions, physics parameters and paint combinations."""
import json
from retail_path import retail_dir
from pathlib import Path

root = Path(__file__).resolve().parents[1]
data = retail_dir(root,"vehicle-source") / "data"


def lines(name):
    for line in (data / name).read_text(encoding="latin1").splitlines():
        line = line.partition("#")[0].partition(";")[0].strip()
        if line:
            yield line


def section(name, heading):
    rows = iter(lines(name))
    for line in rows:
        if line == heading:
            break
    else:
        raise ValueError(f"Missing {heading} in {name}")
    for line in rows:
        if line == "end":
            return
        yield [value.strip() for value in line.split(",")]


palette = [list(map(int, row)) for row in section("carcols.dat", "col")]
colors = {}
for name, *values in section("carcols.dat", "car"):
    indices = [int(value) for value in values if value]
    colors[name] = list(zip(indices[::2], indices[1::2], strict=True))
handling = {row[0]: row[1:] for row in map(str.split, lines("handling.cfg"))}
cars = []
for row in section("default.ide", "cars"):
    if row[3] == "car":
        cars.append(dict(id=int(row[0]), model=row[1], txd=row[2], handling_id=row[4],
                         traffic_class=row[7], frequency=int(row[8]), handling=handling[row[4]], wheel=int(row[11]), scale=float(row[12]),
                         colors=colors.get(row[1], [])))
(root / "build/disc/vehicle-catalog.json").write_text(json.dumps(dict(palette=palette, cars=cars)))
print(f"{len(cars)} original car definitions, {len(palette)} paint colors")

# Preserve retail ordering shared by the model bank and trainer.
with (root / "build/disc/vehicle_dynamics.h").open("w") as header:
    allowed = {"normal", "executive", "poorfamily", "richfamily", "worker", "big", "taxi"}
    pool = [i for i, car in enumerate(cars) if car["traffic_class"] in allowed and car["frequency"] > 0]
    print("static const unsigned char road_cars[]={" + ",".join(map(str, pool)) + "};", file=header)
    rear_engines = {"infernus", "cheetah", "vicechee", "comet", "bfinject", "bus", "coach", "bloodra", "bloodrb"}
    print("static const unsigned char rear_engine[]={" + ",".join(str(int(c["model"] in rear_engines)) for c in cars) + "};", file=header)
    print("static const struct Dynamics {short spring,damping,bump,droop,damage,height,com_z,grip,loss,bias,antidive,traction_bias,brake_bias,com_x,com_y,steer_lock,mass,radius; char drive;} dynamics[]={", file=header)
    for car in cars:
        h = list(car["handling"])
        values = [max(1, round(float(h[i])*scale)) for i, scale in [(20,28),(21,780),(25,64),(26,-64),(23,256)]]
        values.extend(round(float(h[i])*scale) for i,scale in [(3,64),(6,64),(8,256),(9,256),(27,256),(28,256),(10,256),(17,256),(4,64),(5,64),(19,4096/360),(0,1)])
        values.append(max(1,round(car["scale"]*32)))
        drive = "R" if car["model"] == "infernus" else h[14]
        print("{" + ",".join(map(str, values)) + ",'" + drive + "'},", file=header)
    print("};", file=header)
