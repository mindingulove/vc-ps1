"""Pack the approved Blender hotel as fixed-point triangles and GPU texture tiles."""
from pathlib import Path
import math
import sys
import bpy

output = Path(sys.argv[-1])
obj = next(o for o in bpy.context.scene.objects if o.type == "MESH")
mesh = obj.data
mesh.calc_loop_triangles()
uvs = mesh.uv_layers.active.data
textures = []
faces = []
for tri in mesh.loop_triangles:
    material = mesh.materials[tri.material_index]
    image = next((n.image for n in material.node_tree.nodes
                  if n.type == "TEX_IMAGE" and n.image), None)
    if image not in textures:
        textures.append(image)
    corners = []
    for loop in tri.loops:
        vert = mesh.vertices[mesh.loops[loop].vertex_index]
        pos = obj.matrix_world @ vert.co
        u, v = uvs[loop].uv
        corners.append((*[round(n * 32) for n in pos], round(u*64), round((1-v)*64)))
    faces.append((textures.index(image), corners))

with output.open("w") as f:
    f.write("static const unsigned short pixels[][4096] = {\n")
    for image in textures:
        colors = []
        if image:
            w,h = image.size
            rgba = image.pixels[:]
        for y in range(64):
            for x in range(64):
                if image:
                    offset = ((h-1-y*h//64)*w+x*w//64)*4
                    rgb = [round(max(0,min(1,v)) ** (1/2.2) * 31) for v in rgba[offset:offset+3]]
                    word = (rgb[0] | rgb[1]<<5 | rgb[2]<<10) or 0x8000
                    if rgba[offset+3] < 0.5:
                        word = 0
                else:
                    word = 0x7fff
                colors.append(str(word))
        f.write("{" + ",".join(colors) + "},\n")
    f.write("};\nstatic const struct Face hotel[] = {\n")
    for index, corners in faces:
        f.write("{%d,{" % index + ",".join("{%d,%d,%d,%d,%d}" % c for c in corners) + "}},\n")
    f.write("};\n")
print(f"{len(faces)} hotel triangles, {len(textures)} tiles")
