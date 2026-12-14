"""Run in background Blender. Convert one rigid RenderWare DFF to a low-poly blend."""
import argparse
from pathlib import Path
import sys

import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent / ".deps"))
sys.path.insert(0,str(Path(__file__).resolve().parent))
from planar import planar_modifier
import DragonFF
from DragonFF.ops.dff_importer import import_dff

args = argparse.ArgumentParser(description=__doc__)
args.add_argument("source", type=Path)
args.add_argument("output", type=Path)
args.add_argument("--ratio", type=float, default=0.4)
args.add_argument("--textures", type=Path, help="Directory of converted PNGs to embed")
args.add_argument("--planar", action="store_true", help="Merge nearly coplanar faces instead of targeting a ratio")
opt = args.parse_args(sys.argv[sys.argv.index("--") + 1:])
if not 0 < opt.ratio <= 1 or opt.output.suffix.lower() != ".blend":
    args.error("Use a .blend output and 0 < ratio <= 1.")
if opt.output.exists():
    args.error("Output already exists.")

bpy.ops.wm.read_factory_settings(use_empty=True)
DragonFF.register()
textures = {}
if opt.textures:
    if not opt.textures.is_dir():
        args.error("Texture directory does not exist.")
    for path in opt.textures.glob("*.png"):
        image = bpy.data.images.load(str(path.resolve()))
        image.pack()
        textures[path.stem] = [image]
import_dff(dict(file_name=str(opt.source.resolve()), txd_images=textures, image_ext="png",
                connect_bones=False, use_mat_split=False, remove_doubles=False,
                create_backfaces=False, group_materials=False, import_normals=True,
                materials_naming="TEX", import_breakable=False))

meshes = [obj for obj in bpy.context.scene.objects if obj.type == "MESH" and obj.dff.type == "OBJ"]
if not meshes:
    raise ValueError("No render meshes in DFF.")
for obj in meshes:
    if obj.data.shape_keys or obj.find_armature():
        raise ValueError(f"{obj.name}: animated deformation requires separate LOD authoring.")


def triangles(mesh):
    mesh.calc_loop_triangles()
    return len(mesh.loop_triangles)


for obj in meshes:
    before = triangles(obj.data)
    if before >= 8 and (opt.planar or opt.ratio < 1):
        bpy.context.view_layer.objects.active = obj
        if obj.data.users > 1:
            obj.data = obj.data.copy()
        if opt.planar:
            modifier = planar_modifier(obj)
        else:
            modifier = obj.modifiers.new("Rigid mesh LOD","DECIMATE")
            modifier.ratio = max(opt.ratio, 4 / before)
            modifier.use_collapse_triangulate = True
        bpy.ops.object.modifier_apply(modifier=modifier.name)
    print(f"{obj.name}: {before} -> {triangles(obj.data)} triangles")

opt.output.parent.mkdir(parents=True, exist_ok=True)
bpy.ops.wm.save_as_mainfile(filepath=str(opt.output.resolve()))
