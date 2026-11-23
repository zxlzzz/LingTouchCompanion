"""出图：v12 戴在头模上的几个角度 + 中线侧面对比（v3 / v11 / v12）"""
import sys,os,numpy as np,trimesh
ME=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,ME)
import build as B
V=B.V
import matplotlib; matplotlib.use('Agg'); import matplotlib.pyplot as plt
from matplotlib import font_manager as fm
fp='/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
fp=fp if os.path.exists(fp) else '/usr/share/fonts/opentype/noto/NotoSerifCJK-Regular.ttc'
fm.fontManager.addfont(fp); plt.rcParams['font.family']=fm.FontProperties(fname=fp).get_name()
def look(eye,target,W=460,Hh=460,fov=34):
    f=target-eye; f/=np.linalg.norm(f); r=np.cross(f,[0,0,1.]); r/=np.linalg.norm(r); u=np.cross(r,f)
    t=np.tan(np.radians(fov/2)); xs=np.linspace(-t,t,W); ys=np.linspace(t,-t,Hh)
    X,Y=np.meshgrid(xs,ys); d=f+X[...,None]*r+Y[...,None]*u; d/=np.linalg.norm(d,axis=-1,keepdims=True)
    return np.tile(eye,(W*Hh,1)),d.reshape(-1,3),(Hh,W)
def render(meshes,eye,target,fov=34):
    o,d,sh=look(np.array(eye,float),np.array(target,float),fov=fov)
    img=np.ones((len(d),3))*0.93; best=np.full(len(d),np.inf)
    L=np.array([0.4,-0.7,0.6]); L/=np.linalg.norm(L)
    for m,col in meshes:
        loc,ri,ti=m.ray.intersects_location(o,d,multiple_hits=False)
        if len(ri)==0: continue
        dist=np.linalg.norm(loc-o[ri],axis=1); k=dist<best[ri]; ri,ti,dist=ri[k],ti[k],dist[k]; best[ri]=dist
        n=m.face_normals[ti]; n=np.where(((n*d[ri]).sum(1)>0)[:,None],-n,n)
        sh_=0.25+0.75*np.clip(n@L,0,1); img[ri]=np.array(col)*sh_[:,None]
    return img.reshape(sh+(3,))
if __name__=='__main__':
    NAME=sys.argv[1] if len(sys.argv)>1 else 'v12'
    M=trimesh.load(os.path.join(ME,f'{NAME}_wearing.ply')); M.merge_vertices()
    os.chdir(B.SRC); Hd=V.head(); C=V.camera(); I=V.imu_box(); S3=V.shell(); os.chdir(ME)
    views=[('正面',[0,-420,42],[0,0,42]),('斜前',[-300,-300,120],[0,-10,42]),('侧面',[-420,-15,45],[0,-15,45]),('斜后上（看带扣和后面敞口）',[-200,260,300],[0,-15,40])]
    fig,axs=plt.subplots(1,4,figsize=(20,5.6))
    for a,(vn,e,t) in zip(axs,views):
        a.imshow(render([(Hd,(0.85,0.84,0.82)),(M,(0.25,0.27,0.3))],e,t)); a.axis('off'); a.set_title(f'{NAME} · {vn}')
    plt.tight_layout(); plt.savefig(os.path.join(ME,f'{NAME}_views.png'),dpi=80); plt.close()
    # 不戴头：看里面
    fig,axs=plt.subplots(1,3,figsize=(16,5.6))
    for a,(vn,e,t,ms) in zip(axs,[('从后面看里面（无相机）',[60,300,140],[0,-20,40],[(M,(0.3,0.32,0.36))]),
                                ('装上相机和 IMU',[60,300,140],[0,-20,40],[(M,(0.3,0.32,0.36)),(C,(0.8,0.3,0.3)),(I,(0.3,0.7,0.3))]),
                                ('左侧带扣特写',[-160,-90,60],[-52,-10,33],[(M,(0.3,0.32,0.36))])]):
        a.imshow(render(ms,e,t,fov=34 if '特写' not in vn else 16)); a.axis('off'); a.set_title(vn)
    plt.tight_layout(); plt.savefig(os.path.join(ME,f'{NAME}_inside.png'),dpi=80); plt.close()
    # 中线侧面对比
    fig,a=plt.subplots(figsize=(8,8))
    hv=Hd.vertices[np.abs(Hd.vertices[:,0])<1.5]; a.plot(hv[:,1],hv[:,2],'.',ms=1,c='#66c')
    for m,c,lw,nm in ((S3,'#bbb',1.2,'v3'),(M,'k',1.8,NAME)):
        p=m.section(plane_origin=[0.3,0,0],plane_normal=[1,0,0])
        for j,d in enumerate(p.discrete): a.plot(d[:,1],d[:,2],c=c,lw=lw,label=nm if j==0 else None)
    import shapely.geometry as sg
    a.fill(*B.K.silhouette(C,[1,2]).exterior.xy,fc='#f88',ec='r',alpha=.35,label='相机')
    a.fill(*sg.Polygon(I.vertices[:,1:]).convex_hull.exterior.xy,fc='#8d8',ec='g',alpha=.35,label='IMU')
    pv=M.section(plane_origin=[0.3,0,0],plane_normal=[1,0,0]); allp=np.vstack(pv.discrete); allp=allp[allp[:,2]<B.K.side_outer()[:,1].max()+0.5]   # 不算顶上带扣
    zmax=allp[:,2].max(); ymin=allp[:,1].min()
    a.axhline(zmax,ls=':',c='k'); a.axvline(ymin,ls=':',c='k')
    a.text(-8,zmax+10,f'{NAME} 壳最高 {zmax:.0f}（v11 76，v3 64）'+('\n上面方块是顶带扣横梁，再高 8' if NAME!='v12' else '')); a.text(ymin+1,-3,f'{NAME} 最前 {abs(ymin):.0f}（v11 49，v3 40）',rotation=90,va='bottom')
    a.set_aspect('equal'); a.grid(alpha=.3); a.set_xlim(-65,30); a.set_ylim(-5,95); a.legend(loc='lower right')
    a.set_xlabel('← 前   后 →  (mm)'); a.set_ylabel('高 (mm)'); a.set_title('中线侧面对比')
    plt.tight_layout(); plt.savefig(os.path.join(ME,f'{NAME}_side.png'),dpi=90)
