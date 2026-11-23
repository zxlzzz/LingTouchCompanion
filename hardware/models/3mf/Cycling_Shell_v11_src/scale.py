"""v11：v3 外形按侧面等比放大（宽度不变），墙厚保持 v3 原厚度。
放大的不动点：中线前脸下沿贴脸处（LIP），前脸那条斜线方向不变。镜腿后段不放大，y=5..45 之间过渡。"""
import numpy as np, trimesh
from geom import *
_LIP0=np.array([-21.637,10.752])    # v3 中线前脸下沿
# 不动点挪到前壁内面那条线上（相机前框前 0.5），这样前壁内面放大后位置不变，相机前缝还是 0.5
_P=cam_to_wear(np.array([[0,0,0.5]]))[0][1:]; _FW=FW[1:]
LIP=_LIP0-((_LIP0-_P)@_FW)*_FW
S_K=1.42
def sstep(a,b,t):
    t=np.clip((t-a)/(b-a),0,1); return t*t*(3-2*t)
def wfac(p): return 1-sstep(5,45,p[:,1])          # 用原坐标的 Y 决定放大多少
def F(p,s=S_K):
    k=1+wfac(p)*(s-1); q=p.copy()
    q[:,1]=LIP[0]+k*(p[:,1]-LIP[0]); q[:,2]=LIP[1]+k*(p[:,2]-LIP[1]); return q
def thickness(S):
    n=S.vertex_normals; o=S.vertices-n*0.02
    loc,ri,_=S.ray.intersects_location(o,-n,multiple_hits=False)
    t=np.zeros(len(o)); t[ri]=np.linalg.norm(loc-o[ri],axis=1)+0.02
    t[(t>4.0)]=0                     # 打不到对面或太厚（实心处）就不修正
    return t
def scaled_shell(s=None):
    s=S_K if s is None else s
    S=shell(); S.merge_vertices(); n=S.vertex_normals.copy(); t=thickness(S)
    mid=S.vertices-n*(t/2)[:,None]
    k=1+wfac(S.vertices)*(s-1)
    n2=n.copy(); n2[:,1:]/=k[:,None]; n2/=np.linalg.norm(n2,axis=1,keepdims=True)
    V=F(mid,s)+n2*(t/2)[:,None]
    W=S.copy(); W.vertices=V; return W,t
if __name__=='__main__':
    W,t=scaled_shell(); print('thk median',np.median(t[t>0]).round(2),'zero',(t==0).mean().round(3))
    print('watertight',W.is_watertight,'vol',round(W.volume/1000,1),'bounds',W.bounds.round(1))
    print('self-intersect check via manifold:'); import manifold3d as mf
    M=mf.Manifold(mf.Mesh(vert_properties=np.asarray(W.vertices,np.float32),tri_verts=np.asarray(W.faces,np.uint32))); print(M.status(), M.volume()/1000)
    W.export('/tmp/v11_shell.stl')
