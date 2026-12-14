"""Use three vertices per authored bark ring while retaining the original crown."""
import math

import bpy
import numpy as np


def triangular_palm(mesh):
    bark = next((i for i, m in enumerate(mesh.materials)
                 if m.name.startswith(("kbtree3_test", "kbbark_test1"))), None)
    if bark is None:
        return mesh
    mesh.calc_loop_triangles()
    trunk = [tri for tri in mesh.loop_triangles if tri.material_index == bark]
    source = np.unique([mesh.vertices[i].co[:] for tri in trunk for i in tri.vertices], axis=0)
    if not len(source) or len(source) % 4:
        return mesh
    rings = source[np.argsort(source[:, 2])].reshape(-1, 4, 3)
    coords = [v.co[:] for v in mesh.vertices]
    faces, materials, uvs = [], [], []
    for tri in mesh.loop_triangles:
        if tri.material_index != bark:
            faces.append(tuple(tri.vertices))
            materials.append(tri.material_index)
            uvs.extend(mesh.uv_layers.active.data[i].uv[:] for i in tri.loops)
    start = len(coords)
    for ring in rings:
        center = ring.mean(axis=0)
        radii = np.ptp(ring, axis=0)[:2] / 2
        for side in range(3):
            angle = side * 2 * math.pi / 3
            coords.append((center[0]+radii[0]*math.cos(angle), center[1]+radii[1]*math.sin(angle), center[2]))
    for level in range(len(rings)-1):
        for side in range(3):
            a = start + level*3 + side
            b = start + level*3 + (side+1)%3
            faces.extend([(a,b,b+3),(a,b+3,a+3)])
            materials.extend([bark,bark])
            uvs.extend([(side/3,level),((side+1)/3,level),((side+1)/3,level+1),
                        (side/3,level),((side+1)/3,level+1),(side/3,level+1)])
    result = bpy.data.meshes.new(mesh.name+"_triangular")
    result.from_pydata(coords, [], faces)
    for material in mesh.materials:
        result.materials.append(material)
    result.polygons.foreach_set("material_index", materials)
    result.uv_layers.new().data.foreach_set("uv", np.asarray(uvs,dtype='f').ravel())
    result.update()
    return result
