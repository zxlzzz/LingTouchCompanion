"""中线侧面：v3 与 v11 对比，标最高、最前"""
from v4 import *
import matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
plt.rcParams['font.sans-serif']=['Noto Sans CJK SC','DejaVu Sans']
B=trimesh.load(OUT+'Cycling_Shell_v11_wearing.ply'); S3=shell(); Hd=head()
fig,ax=plt.subplots(figsize=(8,8)); x=0.3
for m,c,lab in [(S3,'0.6','v3'),(B,'k','v11')]:
    s=m.section(plane_origin=[x,0,0],plane_normal=[1,0,0]); v=s.vertices
    for i,l in enumerate(s.discrete): ax.plot(l[:,1],l[:,2],c,lw=1.2,label=lab if i==0 else None)
    z=v[:,2].max(); y=v[:,1].min(); ax.axhline(z,color=c,ls=':',lw=.8); ax.axvline(y,color=c,ls=':',lw=.8)
    ax.text(30,z+1,f'{lab} 最高 {z:.0f}',color=c); ax.text(y-1,-8,f'{lab} 最前 {-y:.0f}',color=c,rotation=90,ha='right')
s=Hd.section(plane_origin=[x,0,0],plane_normal=[1,0,0]); ax.plot(s.vertices[:,1],s.vertices[:,2],'b.',ms=.6)
for m,c,lab in [(imu_box(),'g','IMU'),(camera(),'r','相机')]:
    s=m.section(plane_origin=[x,0,0],plane_normal=[1,0,0])
    for i,l in enumerate(s.discrete): ax.plot(l[:,1],l[:,2],c,lw=.8,label=lab if i==0 else None)
ax.set_xlim(-70,45);ax.set_ylim(-10,100);ax.set_aspect('equal');ax.grid(alpha=.3);ax.legend(loc='lower right')
ax.set_xlabel('← 前   (mm)   后 →');ax.set_ylabel('高 (mm)');ax.set_title('中线侧面：v3 vs v11')
plt.savefig(OUT+'Cycling_Shell_v11_side.png',dpi=100,bbox_inches='tight')
