"""One-degree planar dissolve used for rigid Vice City models."""
import math
def planar_modifier(obj):
    modifier=obj.modifiers.new("Planar LOD","DECIMATE")
    modifier.decimate_type="DISSOLVE"
    modifier.angle_limit=math.radians(1)
    modifier.delimit={"NORMAL","MATERIAL","SEAM","SHARP","UV"}
    return modifier

def dissolved_copy(mesh):
    """Evaluate the same delimiters in BMesh without rebuilding the full scene."""
    import bpy,bmesh
    bm=bmesh.new()
    bm.from_mesh(mesh)
    bmesh.ops.dissolve_limit(bm,angle_limit=math.radians(1),verts=list(bm.verts),edges=list(bm.edges),
                             delimit={'NORMAL','MATERIAL','SEAM','SHARP','UV'})
    result=mesh.copy()
    bm.to_mesh(result)
    bm.free()
    return result
