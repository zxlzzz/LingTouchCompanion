"""v12 轮廓线：中线侧面（Y,Z）外轮廓线、正面（X,Z）外轮廓。改形状只改下面的参数。
佩戴坐标：X 横向，Y 向后，Z 向上，mm。相机、IMU、头的位置沿用 v11（Cycling_Shell_v11_src）。"""
import sys,os,numpy as np
ME=os.path.dirname(os.path.abspath(__file__)); SRC=os.path.join(os.path.dirname(ME),'Cycling_Shell_v11_src'); sys.path.insert(0,SRC)
_cwd=os.getcwd(); os.chdir(SRC)
from v4 import camera,imu_box,shell,head,imu_local,cam_to_wear,UP,L_IMU,H_IMU,W_IMU
os.chdir(_cwd)
import shapely.geometry as sg, shapely.ops as so
WALL=1.6; GAP_CAM=1.0; GAP_IMU=0.6
LIP=np.array([-21.64,10.75])   # v3 中线下沿贴脸点（外面）
R_NOSE=9.0                     # 侧面前上角圆角
SAG_TOP=2.5                    # 侧面顶壁拱高
R_CORNER=5.0                   # 正面四角圆角
def silhouette(m,ax):
    t=m.triangles[:,:,ax]; return so.unary_union([sg.Polygon(p) for p in t if sg.Polygon(p).area>1e-6]).buffer(0)
def _imu_pts():
    c=lambda a,b: cam_to_wear(np.array([[0,*imu_local(np.array([a]),np.array([b]))[0]]]))[0][1:]
    return c(0,0),c(0,H_IMU),c(L_IMU,H_IMU)        # 前下、前上、后上
def side_outer(n=60,R=None):
    """外轮廓线：下沿 → 前壁直线（沿相机 30° 前倾，同 v3）→ 前上圆角 → 弧顶 → 截到 IMU 尾端"""
    ff,ft,rt=_imu_pts(); o=GAP_IMU+WALL
    R_NOSE=R if R is not None else nose_radius()
    u=(rt-ft)/np.linalg.norm(rt-ft); nt=np.array([u[1],-u[0]])
    if nt[1]<0: nt=-nt                                  # 顶面朝外（朝上）的法向
    f=UP[1:]/np.linalg.norm(UP[1:]); nf=np.array([f[1],-f[0]])
    if nf[0]>0: nf=-nf                                  # 前壁朝外（朝前）的法向
    # IMU 前下角若顶到前壁，前壁整条往前让（下沿跟着挪）
    Ib=sg.Polygon(imu_box().vertices[:,1:]).convex_hull.buffer(o,64)
    need=max(0.0,max(np.array(Ib.exterior.coords)@nf)-LIP@nf)
    lip=LIP+need*nf
    # 圆心：离前壁线、顶面偏移线各 R_NOSE（都往里）
    A=np.array([nf,nt]); bvec=np.array([lip@nf-R_NOSE,(ft+o*nt)@nt-R_NOSE])
    c=np.linalg.solve(A,bvec)
    p_f=c+R_NOSE*nf; p_t=c+R_NOSE*nt
    a0=np.arctan2(nf[1],nf[0]); a1=np.arctan2(nt[1],nt[0])
    if a1>a0: a1-=2*np.pi
    nose=c+R_NOSE*np.c_[np.cos(np.linspace(a0,a1,n)),np.sin(np.linspace(a0,a1,n))]
    tail=rt+o*nt
    t=np.linspace(0,1,n); top=p_t+np.outer(t,tail-p_t)+np.outer(SAG_TOP*4*t*(1-t),nt)
    front=lip+np.outer(np.linspace(0,1,n),p_f-lip)
    return np.vstack([front,nose[1:],top[1:]])
def side_wall(R=None):
    L=sg.LineString(side_outer(R=R)); I=L.offset_curve(WALL)
    if I.distance(sg.Point(_imu_pts()[0]))>L.distance(sg.Point(_imu_pts()[0])): I=L.offset_curve(-WALL)
    ci=np.array(I.coords)
    if np.linalg.norm(ci[0]-L.coords[0])>np.linalg.norm(ci[-1]-L.coords[0]): ci=ci[::-1]
    return sg.Polygon(np.vstack([np.array(L.coords),ci[::-1]])).buffer(0)
CAP_UP=8.0   # 正面平台比侧面最高处再高一截：顶面由侧面弧顶决定，两者不重合（重合处圆滑相交会把顶削低）
def front_outer(n=80):
    """正面：中间平台盖住 IMU，往两边平滑降到相机肩；下沿沿用 v3"""
    ztop=side_outer()[:,1].max()+CAP_UP
    xi=W_IMU/2+GAP_IMU+WALL
    C=silhouette(camera(),[0,2]).buffer(GAP_CAM+WALL+0.3); hw=C.bounds[2]   # +0.3：壳内面不和相机腔侧面重合
    zs=C.intersection(sg.box(hw-12,0,hw,200)).bounds[3]     # 相机肩高
    x=np.linspace(-hw,hw,4*n); s=np.clip((np.abs(x)-xi)/(hw-xi),0,1)
    z=ztop-(ztop-zs)*(0.5-0.5*np.cos(np.pi*s))
    up=sg.Polygon(np.vstack([np.c_[x,z],[[hw,0],[-hw,0]]]))
    low=silhouette(shell(),[0,2])
    F=up.intersection(low.union(sg.box(-hw,30,hw,200))).buffer(-R_CORNER).buffer(R_CORNER)
    return F

_RN=None
def nose_radius():
    """前上角圆角：取不超过 R_NOSE、且壳内面不碰 IMU（留 GAP_IMU）的最大值"""
    global _RN
    if _RN is None:
        ins=sg.Polygon(imu_box().vertices[:,1:]).convex_hull.buffer(GAP_IMU)
        r=R_NOSE
        while r>1 and side_wall(R=r).intersection(ins).area>1e-3: r-=0.25
        _RN=r
    return _RN
