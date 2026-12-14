"""Resolve shared textures for scenes built before the reVC generic TXD was imported."""
from pathlib import Path
import re
from collections import defaultdict
from functools import lru_cache
from hashlib import sha256
import bpy

def resolve_shared_textures(folder):
    candidates=defaultdict(list)
    for path in sorted(folder.parent.glob('*/*.png')):
        candidates[path.stem].append(path)

    @lru_cache(None)
    def shared(name):
        direct=folder/(name+'.png')
        if direct.is_file():return direct
        paths=candidates[name]
        if paths and len({sha256(p.read_bytes()).digest() for p in paths})==1:
            return paths[0]
        return None

    for mat in bpy.data.materials:
        if mat.use_nodes and any(n.type=='TEX_IMAGE' and n.image for n in mat.node_tree.nodes):
            continue
        name=re.sub(r'\.\d{3,}$','',mat.name).lower()
        file=shared(name)
        if file is None:continue
        image=bpy.data.images.load(str(file),check_existing=True)
        mat.use_nodes=True
        nodes=mat.node_tree.nodes
        shader=next(n for n in nodes if n.type=='BSDF_PRINCIPLED')
        tex=nodes.new('ShaderNodeTexImage');tex.image=image
        mat.node_tree.links.new(tex.outputs['Color'],shader.inputs['Base Color'])
        mat.node_tree.links.new(tex.outputs['Alpha'],shader.inputs['Alpha'])
