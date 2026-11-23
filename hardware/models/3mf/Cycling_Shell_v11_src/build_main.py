"""生成 Cycling_Shell_v11.3mf（打印姿态）。在本文件夹运行：python build_main.py
v11 = v3 侧面按下沿贴脸处等比放大 1.44 倍（宽度、墙厚、镜腿后段不变），IMU 叠在相机上方、顺着顶壁。"""
from v4 import *
import scale
S_K=1.44
def head_cut(gap=1.5,step=1.0):
    """额头：放大后顶壁末端会伸进额头。按头模每个 (x,z) 最靠前的 y 往前留 gap，做成往后的实体切掉（只管 z>35 的额头段）"""
    h=head(); v=h.vertices; xs=np.arange(-64,64.1,step); zs=np.arange(35,120.1,step)
    ix=np.round((v[:,0]-xs[0])/step).astype(int); iz=np.round((v[:,2]-zs[0])/step).astype(int)
    ok=(ix>=0)&(ix<len(xs))&(iz>=0)&(iz<len(zs))
    Y=np.full((len(xs),len(zs)),400.); np.minimum.at(Y,(ix[ok],iz[ok]),v[ok,1])
    from scipy.ndimage import grey_erosion
    Y=grey_erosion(Y,size=3)-gap                       # 邻格取最靠前，防止网格稀处漏切
    nx,nz=Y.shape; X,Z=np.meshgrid(xs,zs,indexing='ij')
    V=np.vstack([np.c_[X.ravel(),Y.ravel(),Z.ravel()],np.c_[X.ravel(),np.full(X.size,400.),Z.ravel()]])
    idx=lambda i,j,o=0:i*nz+j+o; off=nx*nz; F=[]
    for i in range(nx-1):
        for j in range(nz-1):
            F+=[[idx(i,j),idx(i+1,j),idx(i+1,j+1)],[idx(i,j),idx(i+1,j+1),idx(i,j+1)],
                [idx(i,j,off),idx(i+1,j+1,off),idx(i+1,j,off)],[idx(i,j,off),idx(i,j+1,off),idx(i+1,j+1,off)]]
    for i in range(nx-1):
        for j in (0,nz-1): F+=[[idx(i,j),idx(i,j,off),idx(i+1,j,off)],[idx(i,j),idx(i+1,j,off),idx(i+1,j)]]
    for j in range(nz-1):
        for i in (0,nx-1): F+=[[idx(i,j),idx(i,j+1),idx(i,j+1,off)],[idx(i,j),idx(i,j+1,off),idx(i,j,off)]]
    m=trimesh.Trimesh(V,np.array(F),process=True); trimesh.repair.fix_normals(m); assert m.is_volume; return m
def build():
    W,_=scale.scaled_shell(S_K)
    Hc=clip_inside(I_(holder(),hull_of(W)),W)
    B=U_([W,Hc]); B=D_(D_(B,window_recess()),windows_final())
    B=D_(B,lbox(-52,52,L_IMU-0.5,80,-12,120))          # 顶壁和 IMU 槽都在 IMU 尾端齐平切，不再往后伸到额头（伸过去只会抬高）
    B=D_(B,head_cut())
    B=U_([B,strap_tab(1),strap_tab(-1)])
    parts=B.split(); B=max(parts,key=lambda m:abs(m.volume))
    return B
def clean(m):
    import manifold3d as mf
    M=mf.Manifold(mf.Mesh(vert_properties=np.asarray(m.vertices,np.float32),tri_verts=np.asarray(m.faces,np.uint32)))
    o=M.to_mesh(); return trimesh.Trimesh(o.vert_properties[:,:3],o.tri_verts,process=False)
def top_normal(B):
    n=B.face_normals; c=B.triangles_center
    m=(np.abs(c[:,0])<40)&(c[:,2]>c[:,2].max()-25)&(n[:,2]>0.7)&(c[:,1]<10)
    a=B.area_faces[m]; v=(n[m]*a[:,None]).sum(0); return v/np.linalg.norm(v)
def print_pose(B):
    from trimesh.geometry import align_vectors
    P=B.copy(); P.apply_transform(align_vectors(top_normal(B),[0,0,-1]))
    P.apply_translation([165-P.bounds[:,0].mean(),160-P.bounds[:,1].mean(),-P.bounds[0,2]]); return P
if __name__=='__main__':
    B=build(); print('watertight',B.is_watertight,'bodies',B.body_count,'cm3',round(B.volume/1000,1),'bounds',B.bounds.round(1))
    B=clean(B); B.export(OUT+'Cycling_Shell_v11_wearing.ply'); assert trimesh.load(OUT+'Cycling_Shell_v11_wearing.ply').is_volume
    P=clean(print_pose(B)); assert P.is_watertight; P.export(OUT+'Cycling_Shell_v11.3mf')
    assert trimesh.load(OUT+'Cycling_Shell_v11.3mf',force='mesh').is_watertight; print('print bbox',P.extents.round(1))
