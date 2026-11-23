from v4 import *
B=trimesh.load(OUT+'Cycling_Shell_v11_wearing.ply'); Hd=head()
I=imu_box(); C0=camera(); C=C0.convex_hull
V=lambda m:0 if m.is_empty else m.volume
print('IMU∩壳',round(V(I_(I,B)),2),'相机∩壳',round(V(I_(C,B)),2))
# 从脸那侧滑入：IMU 沿 IMU 后向，相机沿相机光轴往后
for name,m,d in [('IMU',I,cam_to_wear(np.c_[[0],imu_local(np.array([1.]),np.array([0.]))])[0]-cam_to_wear(np.c_[[0],imu_local(np.array([0.]),np.array([0.]))])[0]),('相机',C,-FW)]:
    d=d/np.linalg.norm(d); hit=max(V(I_(m.copy().apply_translation(d*t),B)) for t in np.arange(1,60,3)); print(name,'滑出路径碰壳体积',round(hit,2))
# 盖住：IMU 顶面点往上（世界 +Z）打射线都打到壳
pts=I.vertices; top=pts[pts[:,2]>np.percentile(pts[:,2],50)]
g=trimesh.sample.sample_surface(I,4000,seed=1)[0]; g=g[g[:,2]>np.percentile(g[:,2],70)]
print('IMU 上方被壳盖住比例',B.ray.intersects_any(g+[0,0,0.05],np.tile([0,0,1.],(len(g),1))).mean().round(3))
gc=trimesh.sample.sample_surface(C,4000,seed=1)[0]
print('相机前方(-Y)被壳挡住比例',B.ray.intersects_any(gc-[0,0.05,0],np.tile([0,-1.,0],(len(gc),1))).mean().round(3))
# 离头
from scipy.spatial import cKDTree
t=cKDTree(Hd.vertices); 
for nm,m in [('壳',B),('IMU',I),('相机',C)]:
    d,_=t.query(trimesh.sample.sample_surface(m,60000,seed=2)[0]); print(nm,'离头最近',d.min().round(1))
print('视野遮挡',fov_block(B))
print('中线最高',B.bounds[1,2].round(1),'最前',-B.bounds[0,1].round(1),'重量约(PLA 1.24, 实心)',round(B.volume*1.24/1000,1),'g')
