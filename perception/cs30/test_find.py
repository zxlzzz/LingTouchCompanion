"""Regression of native geometry using known planes, holes, and reach boundaries.

Synthetic input is confined to this offline test; production pages have no fake source.
"""
import json
import subprocess
import tempfile
from pathlib import Path
import cv2
import numpy as np
from build_find_host import ROOT,build
from measure_registration import calibration,points,project

def main():
    exe=build();c=calibration()
    pitch=np.deg2rad(40);up=np.array([0,-np.cos(pitch),-np.sin(pitch)])
    forward=np.array([0,-np.sin(pitch),np.cos(pitch)])
    height=.65
    rays=points(np.full((480,640),1000,dtype=np.uint16),c)
    denom=rays@up
    z=np.divide(-height,denom,out=np.zeros_like(denom),where=np.abs(denom)>.05)
    good=np.isfinite(z)&(z>.2)&(z<4.5)
    base=np.uint16(np.where(good,np.clip(z*1000,0,4500),0))
    # RGB ray -> depth-frame ray, transformed using measured extrinsics.
    rgb=c['rgb'];K=np.array([[rgb[0]/3,0,rgb[2]/3],[0,rgb[1]*4/9,rgb[3]*4/9],[0,0,1.]])
    yy,xx=np.indices((480,640));pix=np.stack([xx,yy],-1).astype(float).reshape(-1,1,2)
    r=cv2.undistortPoints(pix,K,np.array(rgb[4:])).reshape(480,640,2)
    rgb_rays=np.dstack([r,np.ones((480,640))]);depth_rays=rgb_rays@c['R']
    origin=-c['R'].T@c['T'];distance=-(height+origin@up)/(depth_rays@up)
    p=origin+depth_rays*distance[:,:,None];fx=p[:,:,0];fy=p@forward
    outputs=[]
    with tempfile.TemporaryDirectory(prefix='find_geometry_') as temp:
        temp=Path(temp)
        for name,x,y,expect,cell,auto in [
            ('near',0,.55,True,.05,0),('before_gate',0,.79,True,.05,0),
            ('after_gate',0,.81,False,.05,0),('side_gate',.42,.5,False,.05,0),
            ('left',-.22,.55,True,.025,0),('fine_auto',.05,.55,True,.05,1)]:
            mask=((fx-x)/.055)**2+((fy-y)/.035)**2<1
            rgba=np.full((480,640,4),235,np.uint8);rgba[:,:,3]=255;rgba[mask]=[245,190,30,255]
            ys,xs=np.where(mask);box=[int(xs.min()),int(ys.min()),int(xs.max()),int(ys.max())]
            depth=base.copy()
            uv,_=project(rays*(depth[:,:,None]/1000),c,'stretch')
            valid=np.isfinite(uv).all(2);u=np.rint(np.where(valid,uv[:,:,0],-100)).astype(int);v=np.rint(np.where(valid,uv[:,:,1],-100)).astype(int)
            inside=(u>=0)&(u<640)&(v>=0)&(v<480)&valid
            holes=np.zeros((480,640),bool);holes[inside]=mask[v[inside],u[inside]];depth[holes]=0
            (temp/'depth.raw').write_bytes(depth.astype('<u2').tobytes());(temp/'rgba.raw').write_bytes(rgba.tobytes())
            args=[str(exe),str(ROOT/'perception/cs30/calibration_0.bin'),str(temp/'depth.raw'),str(temp/'rgba.raw'),*map(str,box),str(cell),str(auto),'0']
            out=json.loads(subprocess.check_output(args).decode('utf-8'))
            assert out['ok'],(name,out)
            assert out['fallback'] and out['depth_points']<50,(name,out)
            assert abs(out['x']-x)<.012 and abs(out['forward']-y)<.012,(name,out,x,y)
            assert out['near']==expect,(name,out)
            assert out['cells'].count('1')>0,(name,out)
            if auto:assert out['cell_m']==.025,out
            outputs.append(dict(case=name,expected_xy=[x,y],result=out))
        # Entirely missing support data must fail and return all-flat, not a made-up distance.
        (temp/'depth.raw').write_bytes(bytes(640*480*2))
        out=json.loads(subprocess.check_output(args).decode('utf-8'))
        assert not out['ok'] and out['cells']=='0'*54,out
        outputs.append(dict(case='no_support',result=out))
    shapes=json.loads(subprocess.check_output([str(exe),'--shape-tests']).decode('utf-8'))
    outputs.append(dict(case='long_strip_centerline',result=shapes['long_strip']))
    outputs.append(dict(case='circle_filled_stable',result=shapes['circle'],noise_frames=shapes['circle_noise_frames']))
    assert shapes['sparse_bridge_separated']
    outputs.append(dict(case='sparse_bridge_separated',passed=True))
    outputs.append(dict(case='separate_3d_layers',result=shapes['layer_selection']))
    outputs.append(dict(case='convex_hull_fills_u',result=shapes['convex_u']))
    outputs.append(dict(case='cell_locked_until_reset',fine=shapes['locked_cell_m'],rebuilt=shapes['reset_cell_m']))
    with tempfile.TemporaryDirectory(prefix='find_layers_real_') as temp:
        temp=Path(temp)
        boxes={10:[278.336181640625,100.00445556640625,303.3704833984375,140.50296020507812],11:[238,94,267,140]}
        for index,box in boxes.items():
            capture=ROOT/'perception/cs30/capture_runs/20261112_001823/preview'
            image=capture/f'shot_{index:03d}.jpg'
            rgba=cv2.cvtColor(cv2.imdecode(np.frombuffer(image.read_bytes(),np.uint8),cv2.IMREAD_COLOR),cv2.COLOR_BGR2RGBA)
            (temp/'rgba.raw').write_bytes(rgba.tobytes())
            out=json.loads(subprocess.check_output([str(exe),str(ROOT/'perception/cs30/calibration_0.bin'),str(image.with_suffix('.depth.raw')),str(temp/'rgba.raw'),*map(str,box),'.05','1','1','41']).decode('utf8'))
            assert out['ok'] and not out['fallback'] and not out['near'],out
            assert .9<out['distance']<1.2 and out['width']<.15 and out['length']<.15,out
            outputs.append(dict(case=f'real_cup_layer_{index:03d}',result=out))
    path=ROOT/'apps/harmony/.hvigor/find-geometry-tests.json';path.parent.mkdir(parents=True,exist_ok=True)
    path.write_text(json.dumps(outputs,ensure_ascii=False,indent=2),encoding='utf-8')
    print(f'{len(outputs)} native geometry cases passed: {path}')

if __name__=='__main__':main()
