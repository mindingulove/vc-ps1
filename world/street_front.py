"""Project the authored Ocean Drive frontage onto its original wall triangles."""
from functools import lru_cache
import numpy as np
from PIL import Image

@lru_cache(maxsize=100)
def pixels(path):
    with Image.open(path) as im:
        return np.asarray(im.convert('RGBA'))

def front_texture(tri,paths,*,protect_opaque=False):
    p=tri['p'].astype(float)
    n=np.cross(p[:,1]-p[:,0],p[:,2]-p[:,0])
    glass=np.array(['hotelwindow' in paths[i] for i in tri['img']])
    front=glass & (n[:,0]>np.abs(n[:,1])*2)
    if not front.any():return None
    normal=n[front,:2].sum(0);normal/=np.linalg.norm(normal)
    # Street faces east. A single coordinate system keeps coplanar glazing,
    # trim and recessed walls aligned when their GPU draw order changes.
    depth=p[:,:,:2]@normal
    tangent=p[:,:,:2]@np.array([-normal[1],normal[0]])
    chosen=depth.min(1)>depth[front].mean()-4
    if not chosen.any():return None
    uv=np.stack((tangent,-p[:,:,2]),axis=-1)
    low=uv[chosen].min((0,1));span=uv[chosen].max((0,1))-low
    if min(span)<2:return None
    xy=(uv-low)/span*[255,127]
    rgba=np.zeros((128,256,4),'u1')
    nearest=np.full((128,256),-np.inf)
    for i in np.flatnonzero(chosen):
        q=xy[i];a,b=q[1:]-q[0];det=a[0]*b[1]-a[1]*b[0]
        if abs(det)<.001:continue
        x,y=np.maximum(0,np.floor(q.min(0)).astype(int))
        X,Y=np.minimum([255,127],np.ceil(q.max(0)).astype(int))
        if X<x or Y<y:continue
        yy,xx=np.mgrid[y:Y+1,x:X+1];dx=xx+.5-q[0,0];dy=yy+.5-q[0,1]
        v=(dx*b[1]-dy*b[0])/det;w=(a[0]*dy-a[1]*dx)/det
        weights=np.stack((1-v-w,v,w),axis=-1)
        win=nearest[y:Y+1,x:X+1];z=weights@depth[i]
        mask=(weights.min(-1)>=-.001)&(z>=win-.001)
        if not mask.any():continue
        path=paths[tri['img'][i]]
        if path:
            tex=pixels(path);h,width=tex.shape[:2];coord=weights@tri['uv'][i]
            color=tex[np.floor((1-coord[:,:,1])*h).astype(int)%h,np.floor(coord[:,:,0]*width).astype(int)%width]
            mask &= color[:,:,3]>=96
        else:
            color=np.broadcast_to((*tri['rgb'][i,:3],255),(*z.shape,4))
        if tri['rgb'][i,3] == 2:
            color=color.copy()
            color[:,:,:3] -= ((color[:,:,:3].astype('u2')+3)//4).astype('u1')
        rgba[y:Y+1,x:X+1][mask]=color[mask]
        win[mask]=z[mask]
    # Keep roofs, soffits and returns on their own retail materials.
    chosen &= n[:,0]>.55*np.linalg.norm(n,axis=1)
    coords=np.rint(np.clip((uv-low)/span,0,1)*[63,31]).astype(int)
    sheet=Image.fromarray(rgba).resize((64,32),Image.Resampling.BOX)
    if not protect_opaque:
        return sheet,chosen,coords
    image=np.array(sheet)
    # PS1 affine interpolation and integer UVs can reach an adjacent texel.
    # On an opaque source triangle, fill transparent samples from its own
    # material. Cutout materials keep their original alpha and UVs.
    for i in np.flatnonzero(chosen):
        path=paths[tri['img'][i]]
        tex=pixels(path) if path else None
        if tex is not None and tex[:,:,3].min()<96:
            chosen[i]=False
            continue
        q=coords[i]
        low_px=np.maximum(q.min(0)-1,0)
        high_px=np.minimum(q.max(0)+1,[63,31])
        x,y=low_px
        X,Y=high_px
        patch=image[y:Y+1,x:X+1]
        if np.all(patch[:,:,3]>=96):
            continue
        yy,xx=np.mgrid[y:Y+1,x:X+1]
        rel=np.stack((xx-x,yy-y),axis=-1)+low_px-q[0]
        basis=(q[1:]-q[0]).T
        weights=rel@np.linalg.pinv(basis).T
        bary=np.concatenate((1-weights.sum(2,keepdims=True),weights),axis=2)
        # Closest point in the triangle supplies a one-texel gutter, also
        # for thin signs whose corners round to a line in the atlas.
        bary=np.maximum(0,bary)
        bary/=bary.sum(2,keepdims=True)
        sample=(patch[:,:,3]<96)&(np.max(abs(bary@q-np.stack((xx,yy),axis=-1)),axis=2)<=1.5)
        if tex is None:
            patch[sample]=(*tri['rgb'][i,:3],255)
        else:
            uv=bary[sample]@tri['uv'][i]
            h,w=tex.shape[:2]
            patch[sample]=tex[np.floor((1-uv[:,1])*h).astype(int)%h,np.floor(uv[:,0]*w).astype(int)%w]
    return Image.fromarray(image),chosen,coords
