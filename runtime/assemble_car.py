"""Assemble the intact Infernus using retail model anchors and its IDE wheel entry."""
from pathlib import Path
import math
import sys
import bpy
from mathutils import Matrix

wheel_library, output = map(Path, sys.argv[sys.argv.index("--") + 1:])
if output.exists():
    raise FileExistsError(output)
with bpy.data.libraries.load(str(wheel_library.resolve())) as (_, target):
    target.objects = ["wheel_rim_l0"]
source = target.objects[0]
for corner in ("lf", "rf", "lb", "rb"):
    anchor = bpy.data.objects[f"wheel_{corner}_dummy"]
    wheel = bpy.data.objects.new(f"rim_{corner}", source.data)
    bpy.context.scene.collection.objects.link(wheel)
    wheel.parent = anchor
    facing = math.pi if corner.startswith("l") else 0
    wheel.matrix_world = (Matrix.Translation(anchor.matrix_world.translation)
                          @ Matrix.Rotation(facing, 4, "Z") @ Matrix.Scale(0.74, 4))
for obj in bpy.context.scene.objects:
    if obj.name.endswith(("_dam", "_vlo")):
        obj.hide_render = True
        obj.hide_set(True)
bpy.ops.wm.save_as_mainfile(filepath=str(output.resolve()))
