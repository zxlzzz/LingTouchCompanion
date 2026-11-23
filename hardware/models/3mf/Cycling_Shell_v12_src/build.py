"""生成 Cycling_Shell_v12（头戴前件）。在本文件夹运行：python3 build.py
外壳不再改 v3/v11 网格：由 contour.py 的侧面、正面轮廓线做成距离场，两者光滑相交得到外形，往里偏一个壁厚挖空（后面、下面敞开），
再加内部件（相机腔、隔板、IMU 槽）、镜头开孔、三个带扣。参数改 contour.py / imu_pose.py / 本文件开头。"""
import os,sys,numpy as np,trimesh
ME=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,ME)
import imu_pose as P
PHI_DEG=21.0                                  # IMU 相对相机的倾角：imu_pose.search() 在离头≥3mm 下取的顶最低处（30° 即水平，旧方案已换掉）
P.set_pose(PHI_DEG,P.feasible(PHI_DEG))
import contour as K
V=P.V; SRC=P.SRC
from skimage.measure import marching_cubes
from scipy.ndimage import distance_transform_edt, map_coordinates
from matplotlib.path import Path
import shapely.geometry as sg
import manifold3d as mf
H_GRID=0.4; K_EDGE=6.0                        # 体素、棱边圆滑程度
CL=1.0; T=1.6; FIT=P.FIT; PART=P.PART
FRONT=2.6
FRONT_OUT=2.76                                  # 前壁外面在相机坐标 z=2.76（v3 前壁那条线），内面在 2.76-T
# ---------------- 2D 距离场 ----------------
def sdf2d(poly,ax0,ax1,res=0.05):
    a=np.arange(ax0[0],ax0[1]+res,res); b=np.arange(ax1[0],ax1[1]+res,res)
    A,B=np.meshgrid(a,b,indexing='ij'); pts=np.c_[A.ravel(),B.ravel()]
    ins=np.zeros(len(pts),bool)
    for g in getattr(poly,'geoms',[poly]):
        m=Path(np.array(g.exterior.coords)).contains_points(pts)
        for h in g.interiors: m&=~Path(np.array(h.coords)).contains_points(pts)
        ins|=m
    ins=ins.reshape(A.shape)
    d=(distance_transform_edt(~ins)-distance_transform_edt(ins))*res
    return d,a[0],b[0],res
def sample2d(f,u,v):
    d,a0,b0,r=f; U,Vv=np.meshgrid((u-a0)/r,(v-b0)/r,indexing='ij')
    return map_coordinates(d,[U,Vv],order=1,mode='nearest').astype(np.float32)
def smax(a,b,k):
    h=np.clip(0.5-0.5*(b-a)/k,0,1); return b*(1-h)+a*h+k*h*(1-h)
# ---------------- 轮廓区域 ----------------
def regions():
    cw=lambda y,z: V.cam_to_wear(np.array([[0,y,z]]))[0][1:]
    oc=K.side_outer(); lip=oc[0]; tail=oc[-1]
    f=V.UP[1:]/np.linalg.norm(V.UP[1:])
    pf=lip-f*((lip[1]+2)/f[1])                        # 前壁直线往下延到 z=-2（两侧下框照 v3 往下垂）
    ib=lambda a,b: V.cam_to_wear(np.array([[0,*V.imu_local(np.array([a]),np.array([b]))[0]]]))[0][1:]
    r2=ib(V.L_IMU+0.5,-FIT-PART)                      # 隔板后端底下
    pc=cw(17.5+FIT,-25); pb=cw(-12.5-CL-T,-25)        # 相机背面（贴额头那面）上、下
    side_out=sg.Polygon(np.vstack([[pf],oc,[r2,pc,pb]])).buffer(0)
    far=np.array([[tail[0]+90,tail[1]],[tail[0]+90,-90],[pf[0],-90]])
    side_open=sg.Polygon(np.vstack([[pf],oc,far])).buffer(0)
    F=K.front_outer(); hw=F.bounds[2]
    front_open=F.union(sg.box(-hw,-90,hw,F.bounds[1]+12)).buffer(0)   # 下面敞开
    return side_out,side_open,F,front_open
def grid():
    xs=np.arange(-66,66+H_GRID,H_GRID,dtype=np.float32); ys=np.arange(-60,24+H_GRID,H_GRID,dtype=np.float32); zs=np.arange(-8,86+H_GRID,H_GRID,dtype=np.float32)
    return xs,ys,zs
def to_mesh(field,xs,ys,zs):
    v,f,_,_=marching_cubes(field,0.0,spacing=(H_GRID,)*3)
    v+=np.array([xs[0],ys[0],zs[0]]); m=trimesh.Trimesh(v,f[:,::-1],process=True)
    if m.volume<0: m.invert()
    return m
def man(m): return mf.Manifold(mf.Mesh(vert_properties=np.asarray(m.vertices,np.float32),tri_verts=np.asarray(m.faces,np.uint32)))
def tm(M): o=M.to_mesh(); return trimesh.Trimesh(o.vert_properties[:,:3],o.tri_verts,process=False)
def shell_fields():
    so,sop,F,fop=regions(); xs,ys,zs=grid()
    rng=lambda arr: (float(arr[0])-2,float(arr[-1])+2)
    ds=sample2d(sdf2d(so,rng(ys),rng(zs)),ys,zs); dso=sample2d(sdf2d(sop,rng(ys),rng(zs)),ys,zs)
    df=sample2d(sdf2d(F,rng(xs),rng(zs)),xs,zs); dfo=sample2d(sdf2d(fop,rng(xs),rng(zs)),xs,zs)
    body=smax(ds[None,:,:],df[:,None,:],K_EDGE)                      # (x,y,z)
    cav=smax(dso[None,:,:]+T,dfo[:,None,:]+T,K_EDGE)
    return body,cav,(xs,ys,zs)
# ---------------- 内部件 ----------------
nbox=V.nbox; lbox=V.lbox
def holder():
    cx=45+CL; ix=V.W_IMU/2+0.5
    e=0.03   # 内部件都比切口多伸 0.03，切出来的面只由切口决定，不和别的面重合
    parts=[nbox(-cx-T-1,-cx+e,-12.5-CL-T,17.5+FIT+3.0,-25,FRONT),     # 相机两侧壁（往外伸进壳壁）
           nbox(cx-e,cx+T+1,-12.5-CL-T,17.5+FIT+3.0,-25,FRONT),
           nbox(-cx-T,-20,-12.5-CL-T,-12.5-CL+e,-25,FRONT),           # 相机底托（避开鼻梁）
           nbox(20,cx+T,-12.5-CL-T,-12.5-CL+e,-25,FRONT),
           nbox(-cx-T,cx+T,-12.5-CL-T+0.2,17.5+FIT+1.0,0.45,FRONT_OUT-0.6),  # 镜头那片前壁内面补到相机前 0.5（同 v3），浅槽挖到 1.5 还剩 1mm
           lbox(-cx-T,cx+T,-12,V.L_IMU+0.5,-FIT-PART,-FIT+e),         # 隔板：上托 IMU、下压相机，一块
           lbox(-ix-T,-ix+e,-3,V.L_IMU+0.5,-FIT-PART,40),             # IMU 两侧挡
           lbox(ix-e,ix+T,-3,V.L_IMU+0.5,-FIT-PART,40)]
    return parts
def cuts():
    cx=45+CL; ix=V.W_IMU/2+0.5
    return [lbox(-ix,ix,-0.3,80,-FIT,V.H_IMU+0.6),                       # IMU 槽，朝脸那头敞开
            nbox(-cx,cx,-12.5-CL,17.5+FIT,-60,0.5),                    # 相机腔，往后敞开；前面停在相机前 0.5
            nbox(-cx-T-2.5,-cx+.5,-7.5,7.5,-27,-13)]                   # USB 口（只穿过侧壁）
# ---------------- 带扣：一根横梁，梁和壳之间留带子缝，一头留窄缝把带子压进去 ----------------
STRAP_W=25.0; STRAP_GAP=3.0; BAR=5.0; POST=4.0; SLIT=1.5   # 带宽、带子缝、横梁粗、窄缝宽（带子到货按实测改）
def strap_loop(origin,n,t,s):
    """origin 贴壳面；n 朝外，t 沿横梁（带宽方向），s 沿带子走向。
    横梁两头立柱连壳，正中切一条窄缝（和带宽垂直）：带子平躺时宽边横跨缝出不来，竖起来转 90° 才能塞进/取出。"""
    L=STRAP_W+1.5; e=POST
    def box(n0,n1,t0,t1,s0,s1):
        b=trimesh.creation.box(bounds=[[n0,t0,s0],[n1,t1,s1]]); v=b.vertices
        b.vertices=origin+v[:,:1]*n+v[:,1:2]*t+v[:,2:3]*s
        if np.linalg.det(np.c_[n,t,s])<0: b.invert()
        return b
    w=BAR/2+2.0   # 立柱沿带子方向比横梁宽，贴壳面积大一些
    return [box(-2.0,STRAP_GAP+BAR,L/2,L/2+e,-w,w),                     # 两头立柱，埋进壳 2mm
            box(-2.0,STRAP_GAP+BAR,-L/2-e,-L/2,-w,w),
            box(STRAP_GAP,STRAP_GAP+BAR,SLIT/2,L/2+0.01,-BAR/2,BAR/2),   # 横梁两半，中间留 SLIT
            box(STRAP_GAP,STRAP_GAP+BAR,-L/2-0.01,-SLIT/2,-BAR/2,BAR/2)]
LOOP_Y=2.3; LOOP_IN=17.5  # 侧带扣中心：相机坐标 y（上下）、离相机背面往前多少；立柱前后共 9mm，躲开右侧 USB 口（相机背面往前 2–12mm）
def loops(body_mesh):
    so,_,F,_=regions(); hw=F.bounds[2]; out=[]
    # 左右：侧壁外面，横梁顺着侧壁后沿（相机背面那条斜线）放，离后沿 8mm；带子往后走
    up=V.UP/np.linalg.norm(V.UP); back=-V.FW/np.linalg.norm(V.FW)
    ctr=V.cam_to_wear(np.array([[0,LOOP_Y,-25+LOOP_IN]]))[0]
    for sgn in (1,-1):
        o=np.array([sgn*hw,ctr[1],ctr[2]])
        out+=strap_loop(o,np.array([sgn,0,0.]),up,back)
    # 顶：弧顶靠后，横梁沿左右，带子沿顶面往后上走
    oc=K.side_outer(); i=len(oc)-1-int(0.22*len(oc)/3); p=oc[i]; d=oc[i+1]-oc[i-1]; d/=np.linalg.norm(d)
    nrm=np.array([-d[1],d[0]]); nrm=nrm if nrm[1]>0 else -nrm
    o=np.array([0,p[0],p[1]])
    out+=strap_loop(o,np.r_[0,nrm],np.array([1.,0,0]),np.r_[0,d])
    return out
def build(with_loops=True):
    body,cav,(xs,ys,zs)=shell_fields()
    shell=np.maximum(body,-cav)
    S=to_mesh(shell,xs,ys,zs); Bd=to_mesh(body,xs,ys,zs); Bc=to_mesh(body+0.6,xs,ys,zs)
    del shell,cav
    Sm=man(S)
    Hm=mf.Manifold.batch_boolean([man(p) for p in holder()],mf.OpType.Add)^man(Bc)   # 内部件切到壳外表面往里 0.6（埋在壁里，不和外表面重合）
    A=Sm+Hm
    if with_loops:
        for p in loops(Bd): A=A+man(p)
    for c in cuts(): A=A-man(c)
    os.chdir(SRC); A=A-man(V.window_recess(depth_floor=1.5))-man(V.windows_final())   ; os.chdir(ME)   # 镜头前浅槽：前壁留 1mm（0.5–1.5）
    M=tm(A); parts=M.split(only_watertight=False); M=max(parts,key=lambda m:m.volume)
    return M,Bd
def print_pose(M):
    """打印姿态：前脸（平的那面）朝下贴板，后面敞口朝上。"""
    from trimesh.geometry import align_vectors
    P=M.copy(); P.apply_transform(align_vectors(V.FW,[0,0,-1]))
    P.apply_translation([165-P.bounds[:,0].mean(),160-P.bounds[:,1].mean(),-P.bounds[0,2]]); return P
def export_all():
    """v12 = 没带扣；v13 = v12 + 中间开窄缝的带扣"""
    OUT=os.path.dirname(ME)
    for name,wl in (('v12',False),('v13',True)):
        M,_=build(with_loops=wl)
        M.export(os.path.join(ME,f'{name}_wearing.ply'))
        P=print_pose(M); fn=os.path.join(OUT,f'Cycling_Shell_{name}.3mf'); P.export(fn)
        R=trimesh.load(fn,force='mesh'); R.merge_vertices()
        print(name,'3mf watertight',R.is_watertight,'bodies',len(R.split(only_watertight=False)),'print bbox',R.extents.round(1),'cm3',round(R.volume/1000,1))

if __name__=='__main__':
    export_all()
