"""简单射线渲染：v3 和 v11 同角度对比（戴在头模上）"""
import sys
from v4 import *
import matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
plt.rcParams['font.sans-serif']=['Noto Sans CJK SC','DejaVu Sans']
def look(eye,target,W=520,Hh=520,fov=32):
    f=target-eye; f/=np.linalg.norm(f); r=np.cross(f,[0,0,1.]); r/=np.linalg.norm(r); u=np.cross(r,f)
    t=np.tan(np.radians(fov/2)); xs=np.linspace(-t,t,W); ys=np.linspace(t,-t,Hh)
    X,Y=np.meshgrid(xs,ys); d=f+X[...,None]*r+Y[...,None]*u; d/=np.linalg.norm(d,axis=-1,keepdims=True)
    return np.tile(eye,(W*Hh,1)),d.reshape(-1,3),(Hh,W)
def render(meshes,eye,target):
    o,d,sh=look(np.array(eye,float),np.array(target,float))
    img=np.ones((len(d),3))*0.93; best=np.full(len(d),np.inf)
    L=np.array([0.4,-0.7,0.6]); L/=np.linalg.norm(L)
    for m,col in meshes:
        loc,ri,ti=m.ray.intersects_location(o,d,multiple_hits=False)
        dist=np.linalg.norm(loc-o[ri],axis=1); k=dist<best[ri]; ri,ti,dist=ri[k],ti[k],dist[k]; best[ri]=dist
        n=m.face_normals[ti]; n=np.where(((n*d[ri]).sum(1)>0)[:,None],-n,n)
        sh_=0.25+0.75*np.clip(n@L,0,1); img[ri]=np.array(col)*sh_[:,None]
    return img.reshape(sh+(3,))
H=head(); S3=shell(); B=trimesh.load(OUT+'Cycling_Shell_v11_wearing.ply')
views=[('正面',[0,-420,40],[0,0,40]),('斜前',[-300,-300,120],[0,10,40]),('侧面',[-420,20,45],[0,20,45]),('斜后上',[-260,260,330],[0,0,45])]
fig,axs=plt.subplots(2,4,figsize=(20,10.5))
for row,(nm,M) in enumerate([('v3',S3),('v11（侧面放大 1.44 倍）',B)]):
    for col,(vn,e,t) in enumerate(views):
        im=render([(H,(0.85,0.84,0.82)),(M,(0.25,0.27,0.3))],e,t); axs[row,col].imshow(im); axs[row,col].axis('off'); axs[row,col].set_title(f'{nm} · {vn}')
plt.tight_layout(); plt.savefig(OUT+'Cycling_Shell_v11_views.png',dpi=80)
