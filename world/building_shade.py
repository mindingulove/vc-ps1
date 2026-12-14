"""Bake indirect light into the Ocean Drive hotels' overlapping dark facade sheets."""
from pathlib import Path
import numpy as np

def shade_hotels(faces, paths, hotel):
    if not hotel.lower().startswith(('xod_', 'od_', 'odn_')):
        return
    # Separate grime overlays share the hotel's footprint. Their backing
    # plaster belongs to a different placement and cannot be sampled here.
    if hotel.lower().startswith('od_dirty'):
        faces['rgb'][:,3]=1
        return
    materials=faces['img'].copy()
    dark=np.isin(materials,[i for i in np.unique(materials) if Path(paths[i]).stem in ('black','black64')])
    if not dark.any():return
    p=faces['p'].astype(float)
    u=p[:,1]-p[:,0];v=p[:,2]-p[:,0]
    n=np.cross(u,v);magnitude=np.linalg.norm(n,axis=1);n/=np.maximum(magnitude[:,None],1e-12)
    uu=(u*u).sum(1);uv=(u*v).sum(1);vv=(v*v).sum(1)
    det=np.maximum(uu*vv-uv*uv,1e-12)
    textured=np.array([bool(paths[i]) for i in materials]) & ~dark & (magnitude>.005)
    for i in np.flatnonzero(dark):
        # Find the parallel plaster or glazing directly behind this decorative sheet.
        d=p[i].mean(axis=0)-p[:,0]
        offset=np.abs((n*d).sum(1))
        du=(d*u).sum(1);dv=(d*v).sum(1)
        b=(vv*du-uv*dv)/det;c=(uu*dv-uv*du)/det
        matches=np.flatnonzero(textured & (np.abs(n@n[i])>.96) & (offset<.55)
                               & (np.minimum(np.minimum(b,c),1-b-c)>-.015))
        if len(matches):
            j=matches[offset[matches].argmin()]
            delta=p[i]-p[j,0];du=delta@u[j];dv=delta@v[j]
            b=(vv[j]*du-uv[j]*dv)/det[j];c=(uu[j]*dv-uv[j]*du)/det[j]
            tex=faces['uv'][j]
            faces['uv'][i]=tex[0]+b[:,None]*(tex[1]-tex[0])+c[:,None]*(tex[2]-tex[0])
            faces['img'][i]=materials[j];faces['rgb'][i]=[192,192,192,1]
        else:
            # A soffit with no backing is solid geometry. Give it reflected street light.
            faces['img'][i]=paths.index('')
            faces['rgb'][i]=[98,94,91,0]
