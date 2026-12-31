# /// script
# dependencies = ["numpy", "Pillow>=10,<13"]
# ///
"""Embed a second, textured driving mesh in the unused bits of page vertex indices."""
import ctypes
from pathlib import Path
import re
import struct
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

out = Path(__file__).resolve().parents[1] / "build/disc"
budget = int(re.search(r"WORDS (\d+)", (out / "building_geometry.h").read_text())[1])*4
simplify = ctypes.CDLL(str(out / "meshopt.dylib")).meshopt_simplifyWithAttributes
ptr, size = ctypes.c_void_p, ctypes.c_size_t
simplify.restype = size
simplify.argtypes = [ptr, ptr, size, ptr, size, size, ptr, size, ptr, size,
                     ptr, size, ctypes.c_float, ctypes.c_uint, ptr]
face = np.dtype([("ids", "<u2", 3), ("uv", "u1", (3,2)), ("tex", "u1"), ("shade", "u1")])

def keeps_outline(xyz, source, reduced):
    # Use the same view directions and tolerances as the original page LOD
    # check. Test both coverage loss and newly filled recesses.
    for horizontal, vertical in ((0,2), (1,2), (3,2), (4,2), (0,1)):
        x = xyz[:,horizontal] if horizontal < 3 else xyz[:,0] + (1 if horizontal == 3 else -1)*xyz[:,1]
        projected = np.column_stack((x, xyz[:,vertical]))
        extent = np.ptp(projected, axis=0)
        if np.any(extent == 0):
            continue
        # Sample cell centers on a 32-pixel grid. Rasterizing at 8x
        # avoids treating every edge-on triangle as a one-cell-wide wall.
        xy = np.rint((projected - projected.min(axis=0)) * 256 / extent.max()).astype(int)
        corners = list(map(tuple, xy.tolist()))
        masks = []
        for triangles in (source, reduced):
            mask = Image.new("L", (256,256))
            draw = ImageDraw.Draw(mask)
            for a,b,c in triangles:
                draw.polygon((corners[a],corners[b],corners[c]), fill=255)
            masks.append(Image.fromarray(np.asarray(mask)[4::8,4::8]))
        before, after = [np.asarray(m) != 0 for m in masks]
        area = np.count_nonzero(before)
        if np.count_nonzero(before ^ after) > max(4, area//10):
            return False
        for occupied, other in zip((before, after), reversed(masks)):
            if np.count_nonzero(occupied & (np.asarray(other.filter(ImageFilter.MaxFilter(3))) == 0)) > max(2,area//100):
                return False
    return True

def driving_mesh(points, faces, box, error, options):
    source_ids = faces["ids"].astype(int)
    xyz = np.ascontiguousarray(points[:,:3],dtype=np.float32)
    # Covered geometry retains its separate depth layer. The other texture
    # seams are already represented by the five baked page views.
    materials = np.where(faces["tex"]==50,1,0)
    coarse=[]
    normal=[]
    side_tags=[]
    for m in np.unique(materials):
        indices = np.ascontiguousarray(source_ids[materials==m].ravel(),dtype=np.uint32)
        result = np.empty_like(indices)
        n = simplify(result.ctypes.data, indices.ctypes.data, len(indices), xyz.ctypes.data,
                     len(xyz), 12, None, 0, None, 0, None, min(len(indices),3*max(8,len(indices)//36)),
                     error, options, None)
        triangles=result[:n].reshape(-1,3)
        a,b,c=xyz[triangles].transpose(1,0,2)
        coarse.extend(triangles)
        normal.extend(np.cross(b-a,c-a))
        side_tags.extend([int(m)]*len(triangles))
    tris=np.asarray(coarse,dtype=int)
    if not tris.size:return None
    # Pick the matching baked elevation for each surviving surface.
    axes=box[[1,2,4],:3].astype(float)-box[0,:3]
    extent=np.linalg.norm(axes,axis=1)
    if min(extent)<1:return None
    direction=np.asarray(normal)@(axes/extent[:,None]).T
    axis=np.argmax(np.abs(direction),axis=1)
    side=np.where(axis==2,4,2*axis+(direction[np.arange(len(axis)),axis]>0))
    used, ids=np.unique(tris,return_inverse=True)
    if len(used)>512 or 2*(len(used)+len(tris))+3>len(faces):return None
    if not keeps_outline(xyz, source_ids, tris):return None
    ids=ids.reshape(-1,3)
    loc=np.clip((xyz[used]-box[0,:3])@axes.T/(extent*extent),0,1)
    x,y,z=loc.T
    coords=np.rint(15*x).astype(int)|(np.rint(15*y).astype(int)<<4)
    coords|=np.rint(9*(1-z)).astype(int)<<8
    coords|=np.rint(9*(1-y)).astype(int)<<12
    vertices=np.column_stack((used,coords)).ravel()
    codes=ids[:,0]|(ids[:,1]<<9)|(ids[:,2]<<18)|(side<<27)|(np.array(side_tags)<<30)
    triangles=np.column_stack((codes&65535,codes>>16)).ravel()
    return np.concatenate((vertices,triangles)),len(used),len(tris)

pages = near_count = far_count = 0
with (out/"BLDNEAR.BIN").open("rb") as original, (out/"building-drive.bin").open("r+b") as bank, (out/"page-drive-views.raw").open("rb") as views:
    while header := original.read(8):
        view=views.read(576)
        if len(view)!=576:
            raise ValueError("Missing baked building view")
        n,f,placement,original_flags = struct.unpack("<4H",header)
        length=(2600+8*n+14*f+64*bool(original_flags&0x8000)+2047)&~2047
        start=original.tell()-8
        original.seek(start+length)
        bank.seek(start)
        data=bytearray(bank.read(length))
        _,_,_,flags=struct.unpack_from("<4H",data)
        if len(data)!=length or n>1024:
            raise ValueError(f"Invalid building record at byte {start}")
        if f<90 or flags & (0x2000|0x0800) or not any(view[64:]):continue
        points=np.frombuffer(data,"<i2",4*n,2600).reshape(-1,4)
        faces=np.frombuffer(data,face,f,2600+8*n)
        if not np.isin(faces["tex"],[254,50,253]).all():continue
        # Bridge supports, land backings and other flat overlays have dedicated
        # ordering rules that an opaque wall texture cannot reproduce.
        if np.any((faces["tex"]==253) & (faces["shade"]>=122)):continue
        box=np.frombuffer(view,"<i2",32).reshape(8,4)
        # Preserve smaller wings when the first reduction changes the outline.
        # A rejected candidate never overwrites the page's existing representation.
        mesh=driving_mesh(points,faces,box,.016,40)
        if mesh is None:
            mesh=driving_mesh(points,faces,box,.002,0)
        if mesh is None:continue
        words,used,nf=mesh
        if len(words)+3>f:continue
        if nf<1 or ((8*n+14*f+3)&~3)+8*used+14*nf>budget:continue
        stream=np.asarray([0x5c31,used,nf,*words],dtype=np.uint16)
        corners=faces["ids"][:len(stream)]
        corners[:,0] |= (stream & 63)<<10
        corners[:,1] |= ((stream>>6)&63)<<10
        corners[:,2] |= (stream>>12)<<10
        data[2088:2600]=view[64:]
        bank.seek(start);bank.write(data)
        pages+=1;near_count+=f;far_count+=nf
    if views.read(1):
        raise ValueError("More baked views than source pages")
print(f"Driving meshes: {pages} pages, {near_count} -> {far_count} triangles")
