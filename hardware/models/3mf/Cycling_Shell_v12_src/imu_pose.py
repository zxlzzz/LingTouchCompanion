"""IMU 新位置：相机顶和 IMU 底之间只留一块隔板（GAP_TOT），尽量往下放；IMU 离头至少 HEAD_MIN。"""
import sys,os,numpy as np,trimesh
ME=os.path.dirname(os.path.abspath(__file__)); SRC=os.path.join(os.path.dirname(ME),'Cycling_Shell_v11_src'); sys.path.insert(0,SRC)
_c=os.getcwd(); os.chdir(SRC); import v4 as V; os.chdir(_c)
PART=1.2; FIT=0.3          # 隔板厚、两面各留的装配余量
GAP_TOT=PART+2*FIT
HEAD_MIN=3.0
def set_pose(phi_deg,p0y,p0z=0.5):
    V.PHI=np.radians(phi_deg); V.P0=np.array([p0y,p0z])
    V.BACK=np.array([-np.sin(V.PHI),-np.cos(V.PHI)]); V.UPI=np.array([np.cos(V.PHI),-np.sin(V.PHI)])
def imu_corners():
    a=np.array([0,V.L_IMU,0,V.L_IMU]); b=np.array([0,0,V.H_IMU,V.H_IMU]); return V.imu_local(a,b)  # 相机(y,z)
_H=None
def head_q():
    global _H
    if _H is None:
        os.chdir(SRC); _H=trimesh.proximity.ProximityQuery(V.head()); os.chdir(_c)
    return _H
def feasible(phi):
    """该倾角下最低的 P0y：IMU 底面在相机前后范围(z∈[-25,0])内离相机顶面 17.5 至少 GAP_TOT"""
    set_pose(phi,0)
    a=np.linspace(0,V.L_IMU,200); yz=V.imu_local(a,np.zeros_like(a)); inside=(yz[:,1]>=-25)&(yz[:,1]<=0)
    return 17.5+GAP_TOT-yz[inside,0].min()
def head_gap():
    I=V.imu_box(); p,_=trimesh.sample.sample_surface(I,4000,seed=2)
    return -head_q().signed_distance(p).max()
def search():
    best=None
    for phi in np.arange(0,22,1.0):
        y=feasible(phi); set_pose(phi,y); g=head_gap()
        if g<HEAD_MIN: continue
        c=V.cam_to_wear(np.c_[np.zeros(4),imu_corners()]); zt=c[:,2].max(); yf=c[:,1].min()
        if best is None or zt<best[2]-1e-6: best=(phi,y,zt,yf,g)
    return best
if __name__=='__main__':
    set_pose(8,24.75); c=V.cam_to_wear(np.c_[np.zeros(4),imu_corners()]); print('v11 imu top',c[:,2].max().round(1),'head',round(head_gap(),1))
    b=search(); print('best phi %.0f p0y %.2f top %.1f front %.1f head %.1f'%b)
