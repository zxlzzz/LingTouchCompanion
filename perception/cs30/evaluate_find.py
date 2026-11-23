"""YOLOv8 640x480 + the app's native RGBD finder, no device required.

Usage (repo root):
  D:/anaconda/envs/LING/python.exe -B perception/cs30/evaluate_find.py CAPTURE --target cup
The capture may contain shot_*.jpg itself or a preview/ subdirectory.
No automatic model/package downloads. --weights and --packages override local defaults.
"""
import argparse
import csv
import json
import os
import subprocess
import sys
import tempfile
import importlib.util
import types
import zipfile
from pathlib import Path

from build_find_host import ROOT, build

LOCAL = Path.home()/'Desktop/cs30_feasibility/model_downloads'

def arguments():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('capture',type=Path)
    p.add_argument('--target',default='banana',help='COCO class name or 0-based category number')
    p.add_argument('--weights',type=Path,default=ROOT/'experiment_runs/find_v8s/yolov8s.pt')
    p.add_argument('--packages',type=Path,default=LOCAL/'python_packages')
    p.add_argument('--calibration',type=Path,default=ROOT/'perception/cs30/calibration_0.bin')
    p.add_argument('--native',type=Path,help='find_cli built by core CMake; otherwise build locally')
    p.add_argument('--out',type=Path)
    p.add_argument('--boxes-json',type=Path,help='JSON map from JPEG filename to xyxy box; bypass detector')
    p.add_argument('--score',type=float,help='Override the canonical FIND score for this evaluation')
    return p.parse_args()

def kept_cells(cells):
    # NewBoardFrame cap, with all six signals flat in find mode.
    kept=['0']*54
    count=0
    for r in range(5,-1,-1):
        for c in [4,3,5,2,6,1,7,0,8]:
            if cells[r*9+c]=='1' and count<20:
                kept[r*9+c]='1';count+=1
    return ''.join(kept)

def main():
    a=arguments()
    supplied=json.loads(a.boxes_json.read_text(encoding='utf-8')) if a.boxes_json else None
    os.environ.setdefault('YOLO_CONFIG_DIR',str(ROOT/'build/find-yolo-config'))
    # Some read-only installations expose the directory but deny its Python files.
    # Reuse the locally downloaded original wheel inside this workspace in that case.
    try: (a.packages/'ultralytics/__init__.py').read_bytes()
    except (PermissionError,FileNotFoundError):
        wheel=LOCAL/'ultralytics-8.3.0-py3-none-any.whl'
        if wheel.is_file():
            a.packages=ROOT/'build/find-python'
            if not (a.packages/'ultralytics/__init__.py').is_file():
                with zipfile.ZipFile(wheel) as z: z.extractall(a.packages)
    if a.packages.is_dir(): sys.path.insert(0,str(a.packages.resolve()))
    # Secondary local dependencies must not override working LING packages (e.g. six).
    if a.packages != LOCAL/'python_packages' and (LOCAL/'python_packages').is_dir():
        sys.path.append(str(LOCAL/'python_packages'))
    try:
        import cv2
        import numpy as np
        import torch
        # Load only the original network classes. Ultralytics' top-level package also
        # imports training/cloud clients; those are unnecessary for offline inference.
        spec=importlib.util.find_spec('ultralytics')
        if spec is None or spec.submodule_search_locations is None:
            raise ImportError('ultralytics==8.3.0 is missing')
        package=types.ModuleType('ultralytics');package.__path__=list(spec.submodule_search_locations)
        package.__version__='8.3.0';sys.modules['ultralytics']=package
    except ImportError as e:
        raise SystemExit(f'{e}\nUse LING Python; install torch, numpy, opencv-python, ultralytics==8.3.0 or pass --packages.')
    if supplied is None and not a.weights.is_file(): raise SystemExit(f'Missing original weights: {a.weights}; supply --weights. No download attempted.')
    native=(a.native or build()).resolve()
    capture=a.capture/'preview' if (a.capture/'preview').is_dir() else a.capture
    files=sorted(capture.glob('*.jpg'))
    if not files: raise SystemExit(f'No JPEG pairs in {capture}')
    out=a.out or capture.parent/f'find_evaluation_{a.target}';out.mkdir(parents=True,exist_ok=True)
    torch.set_num_threads(4)
    network=torch.load(a.weights,map_location='cpu',weights_only=False)['model'].float().eval().cpu() if supplied is None else None
    names=network.names if network is not None else {39:'bottle',41:'cup',46:'banana'}
    category=int(a.target) if a.target.isdigit() else next((i for i,n in names.items() if n==a.target),-1)
    if category not in names: raise SystemExit(f'Unknown class {a.target}: {names}')
    settings={}
    for line in (ROOT/'core/config/lingtouch_defaults.conf').read_text(encoding='utf-8').splitlines():
        line=line.split('#')[0].strip()
        if '=' in line:
            key,value=map(str.strip,line.split('=',1));settings[key]=value
    profile='FIND_BOTTLE_' if category==39 else 'FIND_CUP_' if category==41 else 'FIND_'
    if settings['FIND_USE_CLASS_OVERRIDES']!='true':profile='FIND_'
    if a.score is None:a.score=float(settings[profile+'SCORE'])
    results=[]
    for j in files:
        depth=j.with_suffix('.depth.raw')
        if not depth.is_file(): raise SystemExit(f'Missing same-exposure depth {depth}')
        im=cv2.imdecode(np.frombuffer(j.read_bytes(),np.uint8),cv2.IMREAD_COLOR)
        if im.shape[:2]!=(480,640): raise SystemExit(f'{j}: requires recorded 640x480')
        boxes=[]
        scores=np.array([0.])
        if supplied is None:
            tensor=torch.from_numpy(np.ascontiguousarray(im[:,:,::-1].transpose(2,0,1))).float()[None]/255
            with torch.inference_mode():
                raw=network(tensor)
                raw=(raw[0] if isinstance(raw,(tuple,list)) else raw)[0].numpy()
            assert raw.shape==(84,6300),raw.shape
            scores=raw[4+category];order=np.argsort(-scores)
            boxes=[]
            for i in order:
                if scores[i]<a.score:break
                x,y,w,h=raw[:4,i];b=[max(0,float(x-w/2)),max(0,float(y-h/2)),min(639,float(x+w/2)),min(479,float(y+h/2))]
                def iou(v):
                    area=max(0,min(v[2],b[2])-max(v[0],b[0]))*max(0,min(v[3],b[3])-max(v[1],b[1]))
                    return area/max(1,(v[2]-v[0])*(v[3]-v[1])+(b[2]-b[0])*(b[3]-b[1])-area)
                if b[2]-b[0]>=3 and b[3]-b[1]>=3 and not any(iou(v)>.45 for v in boxes): boxes.append(b)
                if len(boxes)>=10:break
    
        else: boxes=[supplied[j.name]] if j.name in supplied else []
        score_label=f'{scores.max():.6f}' if supplied is None else 'box override'
        record={'box_source':'supplied' if supplied is not None else 'detector','image':j.name,'target':names[category],'category':category,'max_score':float(scores.max()) if supplied is None else None,'boxes':boxes,'grids':{}}
        annotated=im.copy()
        if boxes:
            b=boxes[0];cv2.rectangle(annotated,(round(b[0]),round(b[1])),(round(b[2]),round(b[3])),(0,128,255),2)
        with tempfile.TemporaryDirectory(prefix='lingtouch_find_') as tmp:
            rgba=Path(tmp)/'rgba.raw';rgba.write_bytes(cv2.cvtColor(im,cv2.COLOR_BGR2RGBA).tobytes())
            for cell in [0,.025,.05]:
                p={'ok':False,'reason':'not detected','cells':'0'*54}
                if boxes:
                    command=[str(native),str(a.calibration.resolve()),str(depth.resolve()),str(rgba),*[str(v) for v in boxes[0]],str(cell if cell else .05),str(int(cell==0)),str(int(names[category] in ['cup','bottle','wine glass'])),str(category)]
                    done=subprocess.run(command,stdout=subprocess.PIPE,stderr=subprocess.PIPE,check=True)
                    p=json.loads(done.stdout.decode('utf-8'))
                record['grids'][str(cell)]=p
                sent=kept_cells(p['cells'])
                p['raised_dots']=p['cells'].count('1');p['encoded_dots']=sent.count('1');p['clipped_dots']=p['raised_dots']-p['encoded_dots']
                canvas=np.full((600,1160,3),(239,247,255),np.uint8);canvas[70:550,:640]=annotated
                cv2.putText(canvas,f'{j.name}  {names[category]} max={score_label}',(20,35),0,.75,(31,36,41),2)
                cv2.putText(canvas,f"{p.get('cell_m',cell)*100:g} cm/cell - {('fallback' if p.get('fallback') else ('centre line' if p.get('line') else 'filled'))}",(665,80),0,.56,(0,100,190),1)
                for r in range(6):
                    for c in range(9):
                        xy=(690+c*49,135+r*49);up=p['cells'][r*9+c]=='1';send=sent[r*9+c]=='1'
                        cv2.circle(canvas,xy,16,(0,104,228) if send else (175,195,215),-1 if send else 1)
                        if up and not send:cv2.circle(canvas,xy,8,(0,104,228),1)
                cv2.putText(canvas,'FAR',(850,110),0,.45,(70,70,70),1)
                cv2.putText(canvas,'NEAR',(850,435),0,.45,(70,70,70),1)
                if p['ok']:
                    lines=[f"x={p['x']:.3f} forward={p['forward']:.3f} m",f"range={p['distance']:.3f} m bearing={p['bearing']:.1f} deg",
                           f"support RMS={1000*p['plane_rms']:.1f} mm n={p['support_points']}",
                           f"near={p['near']} / signals flat / limit 20",
                           'solid=encoded; ring=clipped by 20-dot cap']
                else:lines=[p['reason'],'no target pattern']
                for k,line in enumerate(lines):cv2.putText(canvas,line,(665,465+k*25),0,.44,(40,50,60),1)
                cv2.imencode('.png',canvas)[1].tofile(out/f'{j.stem}_{cell*100:g}cm.png')
        results.append(record)
        auto=record['grids']['0'];print(f"{j.name}: {names[category]} max={score_label}; auto={auto.get('cell_m',0)*100:g}cm dots={auto['raised_dots']} encoded={auto['encoded_dots']} range={auto.get('distance')} near={auto.get('near')}; "+', '.join(f"{c}m ok={p['ok']}" for c,p in record['grids'].items()),flush=True)
    (out/'results.json').write_text(json.dumps({'model':str(a.weights),'input':[1,3,480,640],'threshold':a.score,'frames':results},ensure_ascii=False,indent=2),encoding='utf-8')
    with (out/'scores.csv').open('w',newline='',encoding='utf-8-sig') as f:
        w=csv.writer(f);w.writerow(['image','target','max_score','detected','auto_cell_m','width_m','length_m','distance_m','near','raised_dots','encoded_dots','clipped_dots','cluster_radius_m'])
        for r in results:
            g=r['grids']['0'];w.writerow([r['image'],r['target'],r['max_score'],bool(r['boxes']),*[g.get(k,'') for k in ['cell_m','width','length','distance','near','raised_dots','encoded_dots','clipped_dots','cluster_radius']]])
    print(out.resolve())

if __name__=='__main__': main()
