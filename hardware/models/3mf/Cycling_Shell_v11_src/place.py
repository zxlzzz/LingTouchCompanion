import numpy as np, trimesh, pickle
from shapely.geometry import Polygon, box
from shapely.ops import unary_union
from geom import *
import scale
def head_region(H,x):
    p=H.section(plane_origin=[x,0,0],plane_normal=[1,0,0]); v=p.vertices[:,1:]; zs=np.arange(-30,150,1.); fy=[]
    for z in zs:
        m=np.abs(v[:,1]-z)<0.8; fy.append(v[m,0].min() if m.any() else np.nan)
    fy=np.array(fy); ok=~np.isnan(fy); pr=np.c_[fy[ok],zs[ok]]
    return Polygon(np.vstack([pr,[[400,pr[-1,1]],[400,pr[0,1]]]])).buffer(0)
def free_region(W,x):
    sec=W.section(plane_origin=[x,0,0],plane_normal=[1,0,0])
    polys=[Polygon(l[:,1:]).buffer(0) for l in sec.discrete if len(l)>3]
    wall=unary_union(polys); c=np.array(max(polys,key=lambda p:p.area).exterior.coords)
    lip=c[c[:,1].argmin()]; top=c[c[:,1].argmax()]
    back=Polygon([lip,(lip[0]+300,lip[1]),(top[0]+300,top[1]),top])
    return wall.convex_hull.union(back).difference(wall.buffer(0.5)), wall
def imu_world(PHI,P0,x=0):
    BACK=np.array([-np.sin(PHI),-np.cos(PHI)]); UPI=np.array([np.cos(PHI),-np.sin(PHI)])
    yz=np.array([P0,P0+36*BACK,P0+36*BACK+15*UPI,P0+15*UPI])
    return Polygon(cam_to_wear(np.c_[np.full(4,x),yz])[:,1:]), yz
def search(W,H,PHI_deg):
    PHI=np.radians(PHI_deg); regs=[]
    for x in (0.3,28.0):
        R,_=free_region(W,x); regs.append(R.difference(head_region(H,x).buffer(4.5)))
    best=None
    for y0 in np.arange(18,60,0.25):
        for z0 in np.arange(-8,2,0.25):
            P,yz=imu_world(PHI,np.array([y0,z0]))
            if yz[:,0].min()<19.5: continue                 # 在相机顶板上方
            if all(R.contains(P) for R in regs):
                top=np.array(P.exterior.coords)[:,1].max()
                if best is None or top<best[0]: best=(top,y0,z0)
    return best
if __name__=='__main__':
    H=head()
    for s in [1.40,1.42,1.44,1.46,1.48,1.50]:
        W,_=scale.scaled_shell(s); b=search(W,H,8.0)
        print(s, b, 'bounds z',W.bounds[1,2].round(1),'front',W.bounds[0,1].round(1)); 
        if b: pickle.dump((s,b),open('/tmp/place.pkl','wb')); break
