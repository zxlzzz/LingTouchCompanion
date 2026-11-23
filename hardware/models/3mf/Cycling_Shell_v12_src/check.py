"""v12 自查：水密、和相机/IMU/头的干涉、视野遮挡、壁厚。"""
import sys,os,numpy as np,trimesh
ME=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,ME)
import build as B
V=B.V
NAME=sys.argv[1] if len(sys.argv)>1 else 'v12'
M=trimesh.load(os.path.join(ME,f'{NAME}_wearing.ply')); M.merge_vertices(); print(NAME)
os.chdir(B.SRC); C=V.camera(); H=V.head(); I=V.imu_box(); os.chdir(ME)
print('watertight',M.is_watertight,'bodies',len(M.split(only_watertight=False)),'vol cm3',round(M.volume/1000,1))
print('bounds',M.bounds.round(1),'size',M.extents.round(1))
from scipy.spatial import cKDTree
ms,_=trimesh.sample.sample_surface(M,400000,seed=4); kd=cKDTree(ms)
for nm,m in (('相机',C),('IMU',I),('头',H)):
    p,_=trimesh.sample.sample_surface(m,120000,seed=3)
    if nm=='头': p=p[(p[:,2]>-10)&(p[:,2]<90)&(p[:,1]<40)]
    inside=np.zeros(len(p),bool)
    for i in range(0,len(p),20000): inside[i:i+20000]=M.contains(p[i:i+20000])
    d,_=kd.query(p); print(f'{nm}: 进壳点 {int(inside.sum())}  最近 {d.min():.2f} mm')
os.chdir(B.SRC); print('视野被挡(射线)',V.fov_block(M)); os.chdir(ME)
