"""v11 沿用 v4/v10 的内部件（相机/IMU 仓、开孔、绑带片），外壳换成 scale.py 的 v3 侧面放大版。原说明：Cycling_Shell_v4：以 v3 网格为输入，整体加高放 IMU，加相机/IMU 仓、镜头窗、USB 口、绑带槽。
坐标：佩戴坐标 X 横向(+X 戴者左)、Y 向后、Z 向上，单位 mm。相机坐标：x 同 X，y 沿相机向上（镜头中心 0），z 沿光轴向前（前框 0）。"""
import json, numpy as np, trimesh
from geom import *
def nat(p,B=None):
    d=p-(B0 if B is None else B); return np.c_[d@XA, d@UP-12.5, d@FW-25]
def sstep(a,b,t):
    t=np.clip((t-a)/(b-a),0,1); return t*t*(3-2*t)
# ---------- 壳顶：整块转到放平的 IMU 上面 ----------
# IMU 姿态（相机坐标 y 向上、z 向前）：和相机平行，前下角在 P0；壳顶贴着 IMU 顶面，顶面是一整块平面
PHI=np.radians(8.0); P0=np.array([24.75,0.5])    # v11：IMU 顺着放大后的顶壁（比相机平 8°），place.py 搜出的最低位置（离头 4.5，在相机顶板上）
BACK=np.array([-np.sin(PHI),-np.cos(PHI)]); UPI=np.array([np.cos(PHI),-np.sin(PHI)])
L_IMU,H_IMU,W_IMU=36.,15.,56.
def imu_local(a,b):            # IMU 局部 (a 往后, b 往上) -> 相机坐标 (y,z)
    return P0+np.outer(a,BACK)+np.outer(b,UPI)
# v3 壳顶内面（相机坐标）：y = 18.9 + 5.2*(z+37)/36，后沿在 z=-36.6
_d_old=np.array([-5.2/36,-1.]); _d_old/=np.linalg.norm(_d_old)
_rot=np.arctan2(BACK[1],BACK[0])-np.arctan2(_d_old[1],_d_old[0])
_R=np.array([[np.cos(_rot),-np.sin(_rot)],[np.sin(_rot),np.cos(_rot)]])
Q_OLD=np.array([18.9+5.2*(0.4)/36,-36.6])
Q_NEW=imu_local(np.array([L_IMU-0.5]),np.array([H_IMU+0.6]))[0]+np.array([0,CAM_FWD])   # 壳顶后沿比 IMU 尾端短 1mm，IMU 尾端朝额头
def cap_T(yz): return (yz-Q_OLD)@_R.T+Q_NEW
def warp_pts(p):
    n=nat(p,B_ORIG); dec=1-sstep(18,50,p[:,1]); k=sstep(14.5,18.5,n[:,1])*dec
    yz=n[:,1:]; d=cap_T(yz)-yz
    return p+(k*d[:,0])[:,None]*UP+(k*d[:,1])[:,None]*FW+(SLIDE*dec)[:,None]*np.array([0,1.,0])
def fill_upper_lens(S):
    """v3 镜片区比边框薄 0.5（喷漆分界）。壳顶转上去以后，上半截镜片区会变成前脸上一块凹进去的长方形：
    把相机顶以上的镜片区补平，镜片区上沿在相机顶附近平滑收掉。"""
    S=S.copy(); S.merge_vertices(); vn=S.vertex_normals.copy(); v=S.vertices.copy(); n=nat(v,B_ORIG)
    c=np.nonzero((n[:,1]>12.0)&(vn[:,1]<-0.2)&(np.abs(v[:,0])<75))[0]
    o=v[c]-vn[c]*0.02; loc,ri,_=S.ray.intersects_location(o,-vn[c],multiple_hits=False)
    th=np.full(len(c),np.nan); th[ri]=np.linalg.norm(loc-o[ri],axis=1)+.02
    m=(th>1.4)&(th<1.6); idx=c[m]
    w=sstep(13,15.5,n[idx,1]); v[idx]+=vn[idx]*((2.0-th[m])*w)[:,None]
    S.vertices=v; return S
def warped_shell():
    S=fill_upper_lens(shell()); S.vertices=warp_pts(S.vertices); return S

# ---------- 相机坐标下的盒子 ----------
def nbox(x0,x1,y0,y1,z0,z1):
    b=trimesh.creation.box(bounds=[[x0,y0,z0],[x1,y1,z1]]); b.vertices=cam_to_wear(b.vertices); return b
U_=lambda ms: trimesh.boolean.union(ms,engine='manifold')
D_=lambda a,b: trimesh.boolean.difference([a,b],engine='manifold')
I_=lambda a,b: trimesh.boolean.intersection([a,b],engine='manifold')
CL=1.0; T=1.6
CAM=dict(x=45.,y0=-12.5,y1=17.5,z0=-25.,z1=0.)
FRONT=2.6   # 墙伸到前壁里（内面约 +1.7，外面约 +3.2）
def lbox(x0,x1,a0,a1,b0,b1):
    """IMU 局部坐标里的盒子 -> 佩戴坐标"""
    bx=trimesh.creation.box(bounds=[[x0,a0,b0],[x1,a1,b1]]); v=bx.vertices
    yz=imu_local(v[:,1],v[:,2]); bx.vertices=cam_to_wear(np.c_[v[:,0],yz]); return bx
def imu_box(): return lbox(-W_IMU/2,W_IMU/2,0,L_IMU,0,H_IMU)
def holder():
    cx=CAM['x']+CL; ix=W_IMU/2+1.0
    parts=[
      nbox(-cx-T,-cx,-12.5-CL-T,17.5+CL+T,-25,FRONT),             # 相机两侧壁
      nbox(cx,cx+T,-12.5-CL-T,17.5+CL+T,-25,FRONT),
      nbox(-cx-T,-20,-12.5-CL-T,-12.5-CL,-25,FRONT),               # 相机底托（避开鼻梁）
      nbox(20,cx+T,-12.5-CL-T,-12.5-CL,-25,FRONT),
      lbox(-ix-T,ix+T,-3,L_IMU+.5,-.5-T,-.5),                      # IMU 托板（往前伸进前壁）
      lbox(-ix-T,-ix,-3,L_IMU+.5,-.5-T,40),                        # IMU 两侧壁，从托板通到壳顶
      lbox(ix,ix+T,-3,L_IMU+.5,-.5-T,40)]
    # v11：相机顶板和 IMU 托板合成一块隔板——下面贴相机顶(留 CL)，上面贴 IMU 底(留 0.5)，中间不留缝
    shelf=I_(nbox(-cx-T,cx+T,17.5+CL,60,-25,FRONT),lbox(-cx-T,cx+T,-10,L_IMU+.5,-40,-.5))
    parts.append(shelf)
    H=U_(parts)
    H=D_(H,lbox(-ix,ix,-1,80,-.5,H_IMU+.6))                        # IMU 槽，朝脸那头敞开
    H=D_(H,nbox(-cx,cx,-12.5-CL,17.5+CL,-40,FRONT-1.0))            # 相机腔
    H=D_(H,nbox(-cx-T-1,-cx+.5,-7.5,7.5,-27,-13))                  # USB 口
    return H
def heightfield_air(W,axis,sign,box,step=0.5,far=300.):
    """壳外面的空气：沿 axis 方向，比壳外表面更靠外(sign)的区域，做成封闭实体。用来把伸出壳外的内部件切掉。"""
    a,b=[i for i in range(3) if i!=axis]
    ga=np.arange(box[0][0],box[0][1]+step,step); gb=np.arange(box[1][0],box[1][1]+step,step)
    p,_=trimesh.sample.sample_surface(W,1500000,seed=7)
    ia=np.round((p[:,a]-ga[0])/step).astype(int); ib=np.round((p[:,b]-gb[0])/step).astype(int)
    ok=(ia>=0)&(ia<len(ga))&(ib>=0)&(ib<len(gb))
    H=np.full((len(ga),len(gb)),-sign*far)
    if sign<0: np.minimum.at(H,(ia[ok],ib[ok]),p[ok,axis]); H[H==far]=far   # 没壳的格子：整列都是空气
    else: H[:]=-far; np.maximum.at(H,(ia[ok],ib[ok]),p[ok,axis])
    if sign<0: H=np.where(H>=far-1,far,H)+0.45; Hf=np.full_like(H,-far)
    else: H=np.where(H<=-far+1,-far,H)-0.45; Hf=np.full_like(H,far)
    na,nb=len(ga),len(gb); A,Bg=np.meshgrid(ga,gb,indexing='ij')
    def pts(h):
        q=np.zeros((na*nb,3)); q[:,a]=A.ravel(); q[:,b]=Bg.ravel(); q[:,axis]=h.ravel(); return q
    V=np.vstack([pts(H),pts(Hf)]); idx=lambda i,j,o=0:i*nb+j+o; F=[]
    off=na*nb
    for i in range(na-1):
        for j in range(nb-1):
            F+= [[idx(i,j),idx(i+1,j),idx(i+1,j+1)],[idx(i,j),idx(i+1,j+1),idx(i,j+1)],
                 [idx(i,j,off),idx(i+1,j+1,off),idx(i+1,j,off)],[idx(i,j,off),idx(i,j+1,off),idx(i+1,j+1,off)]]
    for i in range(na-1):
        for j in (0,nb-1):
            F+=[[idx(i,j),idx(i,j,off),idx(i+1,j,off)],[idx(i,j),idx(i+1,j,off),idx(i+1,j)]]
    for j in range(nb-1):
        for i in (0,na-1):
            F+=[[idx(i,j),idx(i,j+1),idx(i,j+1,off)],[idx(i,j),idx(i,j+1,off),idx(i,j,off)]]
    m=trimesh.Trimesh(V,np.array(F),process=True); trimesh.repair.fix_normals(m); return m
def clip_inside(H,W):
    """内部件只留在壳外表面以内：切掉壳前面(-Y)和壳顶上面(+Z)的部分。"""
    front=heightfield_air(W,1,-1,((-62,62),(0,95)))
    top=heightfield_air(W,2,1,((-62,62),(-60,20)))
    return D_(D_(H,front),top)
def hull_of(W):
    v=W.vertices; return trimesh.convex.convex_hull(v[v[:,1]<48])

# ---------- 镜头窗：每个光学件按视野 100°x75° 往外扩的锥台 ----------
HA,VA=np.radians(50.5),np.radians(38)
def frustum(cx,shape,z0=-1.0,z1=9.0,n=32,mode='mink',ha=None,va=None):
    """口径（圆或矩形）与视野矩形的闵可夫斯基和：远端是圆角矩形，四角也不挡。"""
    if shape[0]=='disc':
        r=shape[1]; t=np.linspace(0,2*np.pi,n,endpoint=False); p=np.c_[r*np.cos(t),r*np.sin(t)]
    else:
        w,h=shape[1],shape[2]; p=np.array([[-w/2,-h/2],[w/2,-h/2],[w/2,h/2],[-w/2,h/2]])
    d=z1-z0; ex,ey=d*np.tan(ha if ha is not None else HA),d*np.tan(va if va is not None else VA)
    if mode=='mink': q=np.vstack([p+[sx*ex,sy*ey] for sx in (-1,1) for sy in (-1,1)])
    else:
        t=np.linspace(0,2*np.pi,n,endpoint=False); q=np.c_[(r+ex)*np.cos(t),(r+ey)*np.sin(t)]
    V=np.r_[np.c_[p[:,0]+cx,p[:,1],np.full(len(p),z0)], np.c_[q[:,0]+cx,q[:,1],np.full(len(q),z1)]]
    m=trimesh.convex.convex_hull(V); m.vertices=cam_to_wear(m.vertices); return m
OPTICS=[(-22,("disc",6.8)),(-6,("disc",2.6)),(7,("rect",7.6,5.1)),(22,("disc",7.3))]
def windows3():
    """三个开口：RGB 椭圆喇叭口；左边小圆件直孔（只稍微倒角）；IR+ToF 合成一个圆角口，四角视野全开。"""
    rgb=frustum(*OPTICS[0],mode='ell')
    small=frustum(*OPTICS[1],ha=np.radians(15),va=np.radians(15))
    dep=trimesh.convex.convex_hull(np.vstack([frustum(*o).vertices for o in OPTICS[2:]]))
    f=U_([rgb,small,dep]); return D_(f,nbox(-60,60,-40,40,-30,0.2))
def windows_final():
    """开孔照 10/5 打印的前件（Front_CS30_Mount_Final.3mf）量出来的：RGB 圆 Ø16.25、ToF 圆 Ø17.25、
    红外发射圆角方孔 10.25x7.0，都是直通孔，以各自光轴为中心。左边小圆件旧前件没开孔，这里也不开。"""
    import shapely.geometry as sg
    rgb=sg.Point(-22,0).buffer(16.25/2,64); tof=sg.Point(22,0).buffer(17.25/2,64)
    ir=sg.box(7-10.25/2+1.5,-7.0/2+1.5,7+10.25/2-1.5,7.0/2-1.5).buffer(1.5,32)
    ms=[]
    for p in (rgb,tof,ir):
        m=trimesh.creation.extrude_polygon(p,height=10.6); m.apply_translation([0,0,-0.6]); m.vertices=cam_to_wear(m.vertices); ms.append(m)
    return U_(ms)
def window_recess(depth_floor=1.5,margin=2.5):   # depth_floor 相对相机前框；前壁内面在 +0.5
    """镜头前面的长圆浅凹槽：外面挖到 z=depth_floor（前壁只剩 1mm），把开孔的深度压短，视野少挡"""
    import shapely.geometry as sg
    p=sg.LineString([(-22,0),(22,0)]).buffer(17.25/2+margin,64)
    m=trimesh.creation.extrude_polygon(p,height=10); m.apply_translation([0,0,depth_floor]); m.vertices=cam_to_wear(m.vertices); return m
def fov_block(body):
    """从每个光学件口径上的点，按 100x75 视野打射线，数被挡住的。"""
    out={}
    for cx,s in OPTICS:
        r=s[1] if s[0]=='disc' else 3.0
        a=np.radians(np.linspace(-50,50,21)); b=np.radians(np.linspace(-37.5,37.5,15))
        A,Bb=np.meshgrid(a,b); d=np.c_[np.tan(A).ravel(),np.tan(Bb).ravel(),np.ones(A.size)]
        d/=np.linalg.norm(d,axis=1,keepdims=True)
        n=0;tot=0
        for ox in (-r*.65,0,r*.65):
            for oy in (-r*.65,0,r*.65):
                o=np.array([[cx+ox,oy,-0.9]]); ow=cam_to_wear(o)[0]
                dw=d[:,:1]*XA+d[:,1:2]*UP+d[:,2:3]*FW
                hit=body.ray.intersects_any(np.tile(ow,(len(dw),1)),dw); n+=hit.sum(); tot+=len(dw)
        out[cx]=f'{n}/{tot}'
    return out

# ---------- 镜腿尾部绑带片：槽 24.5 x 3.4（量自 10/5 打印的旧前件），竖直 ----------
import shapely.geometry as sg
def extrude_poly(poly,w0,w1):
    m=trimesh.creation.extrude_polygon(poly,height=w1-w0); m.apply_translation([0,0,w0]); return m
def strap_tab(sign):
    end=np.array([91.97,132.45]); dirv=np.array([0.143,0.99]); dirv/=np.linalg.norm(dirv); nrm=np.array([dirv[1],-dirv[0]])
    zb,zt=40.2,52.2; top=zb+29.5        # 片高 29.5：顶低于眼镜顶面，打印时顶面能整块贴板
    # (u,v)：u 沿镜腿往后（尾端 u=0），v=z
    us=np.linspace(-32,-14,40); vt=zt+(top-zt)*(lambda t:t*t*(3-2*t))((us+32)/18)
    ramp=sg.Polygon(np.r_[np.c_[us,vt],[[-14,zb],[-32,zb]]])
    plate=sg.box(-14,zb,0,top).buffer(-4,join_style=1).buffer(4,join_style=1)
    plate=plate.union(sg.box(-14,zb,-6,top-6)).union(sg.box(-14,zb,0,zb+6))   # 只圆尾端上角
    prof=ramp.union(plate).buffer(.01)
    slot=sg.LineString([(-7,zb+2.5+1.7),(-7,top-2.5-1.7)]).buffer(1.7)   # 槽 24.5 x 3.4
    prof=prof.difference(slot)
    m=extrude_poly(prof,-2.5,2.5)        # 局部 (u,v,w)
    u,v,w=m.vertices[:,0],m.vertices[:,1],m.vertices[:,2]
    xy=end+u[:,None]*dirv+w[:,None]*nrm
    m.vertices=np.c_[xy[:,0],xy[:,1],v]
    if sign<0: m.vertices[:,0]*=-1; m.invert()
    return m
