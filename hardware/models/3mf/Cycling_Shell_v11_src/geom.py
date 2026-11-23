"""共用：读 v3 外壳、CS30 外形（cam_native.npz 由 cam.py 从 CS30_customer.stp 三角化得到）和头模，相机到佩戴坐标的换算。"""
import json, numpy as np, trimesh
import os
HERE=os.path.dirname(os.path.abspath(__file__))
U=os.path.dirname(HERE)+os.sep          # hardware/models/3mf/
OUT=U
T=np.radians(30)
UP=np.array([0,-np.sin(T),np.cos(T)]); FW=np.array([0,-np.cos(T),-np.sin(T)]); XA=np.array([1.,0,0])
B_ORIG=np.array([0,3.,26.])      # v1–v3 用的相机后下棱（y,z）
SLIDE=0.0                         # v10：外形就是 v3，不整体挪
CAM_FWD=1.2                       # 相机沿光轴往前挪 1.2（同 v10）
B0=B_ORIG+CAM_FWD*FW
def cam_to_wear(p, B=B0):
    p=np.atleast_2d(p); return B+p[:,:1]*XA+(p[:,1:2]+12.5)*UP+(p[:,2:3]+25)*FW
def camera(B=B0):
    d=np.load(os.path.join(HERE,'cam_native.npz')); v,f=d['v'],d['f']
    ok=((v[f][:,:,1]>-12.6)&(v[f][:,:,1]<17.6)&(v[f][:,:,2]<.3)).all(1)
    m=trimesh.Trimesh(v,f[ok],process=False); m.remove_unreferenced_vertices()
    m.vertices=cam_to_wear(m.vertices,B); return m
def shell(): return trimesh.load(U+'Cycling_Shell_v3.3mf',force='mesh')
def head():
    h=trimesh.load(U+'Headset_Inputs/Medium_Symmetry.stl')
    h.apply_transform(np.array(json.load(open(U+'Headset_Inputs/datums.json'))['head_native_to_wearing'])); return h
