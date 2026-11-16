"""Reproduce CS30 VGA registration evidence using the recorded calibration and pairs."""
import json
import struct
from pathlib import Path
import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[2]

def fields(data):
    out, i = {}, 0
    def varint():
        nonlocal i
        v = s = 0
        while True:
            b = data[i]; i += 1
            v |= (b & 127) << s
            if b < 128: return v
            s += 7
    while i < len(data):
        key = varint(); n, w = key >> 3, key & 7
        if w == 0: v = varint()
        elif w == 2:
            length = varint(); v = data[i:i+length]; i += length
        elif w == 5:
            v = struct.unpack_from('<f', data, i)[0]; i += 4
        elif w == 1: v = data[i:i+8]; i += 8
        else: raise ValueError(w)
        out[n] = v
    return out

def calibration(path=None):
    f = fields(Path(path or ROOT/'perception/cs30/calibration_0.bin').read_bytes())
    k, d = fields(f[1]), fields(f[2])
    rgb = np.frombuffer(f[15], '<f4').astype(float)
    return dict(depth=[k[i] for i in range(1,5)], distortion=[d[i] for i in range(1,6)],
                rgb=rgb.tolist(), R=np.frombuffer(f[16],'<f4').reshape(3,3).astype(float),
                T=np.frombuffer(f[17],'<f4').astype(float)/1000)

def points(depth, c):
    fx,fy,cx,cy=c['depth']
    yy,xx=np.indices(depth.shape)
    # Same radial bisection + tangential Newton inversion as depth_geometry.cpp.
    k1,k2,p1,p2,k3=c['distortion']
    radius=np.arange(0,4.00001,.0001)
    g=radius*(1+k1*radius**2+k2*radius**4+k3*radius**6)
    peaks=np.where(np.diff(g)<=0)[0];rmax=radius[peaks[0]] if len(peaks) else 4.
    gmax=rmax*(1+k1*rmax*rmax+k2*rmax**4+k3*rmax**6)
    xd=(xx-cx)/fx;yd=(yy-cy)/fy;rd=np.hypot(xd,yd)
    valid=rd<gmax;lo=np.zeros_like(rd);hi=np.full_like(rd,rmax)
    for _ in range(60):
        mid=(lo+hi)/2;gm=mid*(1+k1*mid**2+k2*mid**4+k3*mid**6)
        lo=np.where(gm<rd,mid,lo);hi=np.where(gm<rd,hi,mid)
    scale=np.divide((lo+hi)/2,rd,out=np.ones_like(rd),where=rd>0)
    x=xd*scale;y=yd*scale
    for _ in range(20):
        r=x*x+y*y;rad=1+k1*r+k2*r*r+k3*r*r*r;dr=k1+2*k2*r+3*k3*r*r
        ex=x*rad+2*p1*x*y+p2*(r+2*x*x)-xd;ey=y*rad+p1*(r+2*y*y)+2*p2*x*y-yd
        j11=rad+2*x*x*dr+2*p1*y+6*p2*x;j12=2*x*y*dr+2*p1*x+2*p2*y
        j22=rad+2*y*y*dr+6*p1*y+2*p2*x;det=j11*j22-j12*j12
        safe=np.where(np.abs(det)>1e-9,det,np.inf)
        x-=np.where(valid,(j22*ex-j12*ey)/safe,0);y-=np.where(valid,(j11*ey-j12*ex)/safe,0)
    x=np.where(valid,x,np.nan);y=np.where(valid,y,np.nan)
    rays=np.stack([x,y],-1)
    z=depth/1000.
    return np.dstack([rays[:,:,0]*z,rays[:,:,1]*z,z])

def project(p,c,mode='sensor43'):
    rgb=c['rgb']; q=p@c['R'].T+c['T']
    if mode=='stretch': sx,sy,oy=1/3,4/9,0
    elif mode=='crop43': sx,sy,oy=4/9,4/9,0
    else: sx,sy,oy=1/3,1/3,60
    # crop43: remove 240 px from the 1920-wide image before scaling.
    ox=-240*sx if mode=='crop43' else 0
    k=np.array([[rgb[0]*sx,0,rgb[2]*sx+ox],[0,rgb[1]*sy,rgb[3]*sy+oy],[0,0,1.]])
    uv,_=cv2.projectPoints(q.reshape(-1,3),np.zeros(3),np.zeros(3),k,np.array(rgb[4:]))
    return uv.reshape(*p.shape[:-1],2),q

def plane_residual(p,roi):
    x0,y0,x1,y1=roi
    ps=p[y0:y1:3,x0:x1:3].reshape(-1,3)
    ps=ps[np.isfinite(ps).all(1)&(ps[:,2]>.2)&(ps[:,2]<4.5)]
    rng=np.random.default_rng(14);best=np.zeros(len(ps),bool)
    for _ in range(100):
        a,b,c=ps[rng.choice(len(ps),3,replace=False)]
        n=np.cross(b-a,c-a);length=np.linalg.norm(n)
        if length<1e-6:continue
        n/=length;keep=np.abs(ps@n-a@n)<.02
        if keep.sum()>best.sum():best=keep
    fit=ps[best];centre=fit.mean(0);_,_,vectors=np.linalg.svd(fit-centre,full_matrices=False)
    errors=(fit-centre)@vectors[-1]
    return {'inliers':len(fit),'rms_mm':float(np.sqrt(np.mean(errors**2))*1000),
            'p95_mm':float(np.percentile(np.abs(errors),95)*1000)}

def main():
    import argparse
    a=argparse.ArgumentParser(); a.add_argument('capture',type=Path); a.add_argument('--out',type=Path,required=True)
    args=a.parse_args(); args.out.mkdir(parents=True,exist_ok=True)
    c=calibration()
    measurements=[]
    for j in sorted(args.capture.glob('*.jpg')):
        im=cv2.imread(str(j)); d=np.fromfile(j.with_suffix('.depth.raw'),'<u2').reshape(480,640)
        p=points(d,c)
        edge=cv2.Canny(np.uint8(np.clip(d,0,3000)/3000*255),12,25)>0
        valid=(d>200)&(d<4500)&edge
        tiles=[]
        for mode in ['stretch','crop43','sensor43']:
            uv,_=project(p,c,mode); v=uv[valid]; v=v[np.isfinite(v).all(1)]
            img=im.copy()
            for x,y in np.rint(v).astype(int):
                if 0<=x<640 and 0<=y<480: img[y,x]=(0,0,255)
            cv2.putText(img,mode,(15,25),0,.7,(0,0,255),2); tiles.append(img)
        cv2.imwrite(str(args.out/(j.stem+'.jpg')),np.hstack(tiles))
        # Table's left outer boundary: depth discontinuity >= 12 cm, foreground
        # side only. ROI is fixed before comparing projection hypotheses.
        front=np.zeros(d.shape,bool)
        front[:,1:] |= (d[:,1:]>200)&((d[:,:-1]>d[:,1:]+120)|(d[:,:-1]<10))
        front[:-1,:] |= (d[:-1,:]>200)&((d[1:,:]>d[:-1,:]+120)|(d[1:,:]<10))
        canny=cv2.Canny(im,60,140)
        distance=cv2.distanceTransform(255-canny,cv2.DIST_L2,cv2.DIST_MASK_PRECISE)
        # Physical depth pixels are selected with the measured mapping, and
        # identical pixels are used to score the rejected hypotheses too.
        uv,_=project(p,c,'stretch')
        selection=front&(d<4500)&(uv[:,:,0]>165)&(uv[:,:,0]<270)&(uv[:,:,1]>300)&(uv[:,:,1]<470)
        values={}
        for mode in ['stretch','crop43','sensor43']:
            projected,_=project(p,c,mode);v=projected[selection]
            v=v[np.isfinite(v).all(1)];v=np.rint(v).astype(int)
            v=v[(v[:,0]>=0)&(v[:,0]<640)&(v[:,1]>=0)&(v[:,1]<480)]
            residual=distance[v[:,1],v[:,0]]
            values[mode]={'count':len(residual),'median_px':float(np.median(residual)) if len(residual) else None,
                          'p95_px':float(np.percentile(residual,95)) if len(residual) else None,
                          'rmse_px':float(np.sqrt(np.mean(residual**2))) if len(residual) else None}
        roi=[260,240,540,430] if int(j.stem.split('_')[-1])<7 else [350,280,520,380]
        fx,fy,cx,cy=c['depth'];yy,xx=np.indices(d.shape);z=d/1000
        plain=np.dstack([(xx-cx)/fx*z,(yy-cy)/fy*z,z])
        norm=np.linalg.norm(p,axis=2)
        radial=p*np.divide(z,norm,out=np.zeros_like(norm),where=norm>0)[:,:,None]
        planes={name:plane_residual(ps,roi) for name,ps in [('optical_undistorted',p),('radial_undistorted',radial),('optical_no_undistortion',plain)]}
        measurements.append({'image':j.name,'roi_rgb':[165,300,270,470],'hypotheses':values,
                             'plane_depth_roi':roi,'plane_hypotheses':planes})
    (args.out/'edge_residuals.json').write_text(json.dumps(measurements,indent=2),encoding='utf-8')
    print(json.dumps(measurements,indent=2))

if __name__=='__main__': main()
