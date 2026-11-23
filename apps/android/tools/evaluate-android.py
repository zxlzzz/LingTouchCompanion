"""Replay Android's production JVM pre/postprocessing + ONNX CPU + shared C++ finder.
No network. LING decodes JPEG; --ort-python selects the local ONNX Runtime environment.
"""
import argparse,json,subprocess,sys,hashlib
from pathlib import Path
import cv2,numpy as np
ROOT=Path(__file__).resolve().parents[3]
p=argparse.ArgumentParser();p.add_argument('--capture',default='20261112_001823');p.add_argument('--target',default='cup',choices=['cup','bottle','banana']);p.add_argument('--reference',type=Path);p.add_argument('--ort-jar',type=Path);p.add_argument('--ort-python',default='D:/anaconda/envs/mid/python.exe');p.add_argument('--java-home',default='D:/DevEco Studio/jbr');a=p.parse_args()
category={'cup':41,'bottle':39,'banana':46}[a.target]
out=ROOT/'experiment_runs/find_android'/('eval_'+a.target+'_'+a.capture);out.mkdir(parents=True,exist_ok=True)
source=ROOT/'apps/android/app/src/main/java/com/lingtouch/companion';classes=ROOT/'apps/android/build/find-tests';classes.mkdir(parents=True,exist_ok=True)
java=Path(a.java_home)/'bin/java.exe';javac=Path(a.java_home)/'bin/javac.exe';tools=ROOT/'apps/android/tools'
subprocess.run([str(javac),'-encoding','UTF-8','-d',str(classes),*[str(source/f) for f in ['FindConfig.java','FindDetection.java','NewBoardFrame.java']],str(tools/'FindReplay.java')],check=True)
capture=ROOT/'perception/cs30/capture_runs'/a.capture/'preview'
for f in sorted(capture.glob('*.jpg')):
 im=cv2.imdecode(np.frombuffer(f.read_bytes(),np.uint8),cv2.IMREAD_COLOR)
 assert im.shape[:2]==(480,640)
 (out/(f.stem+'.rgba')).write_bytes(cv2.cvtColor(im,cv2.COLOR_BGR2RGBA).tobytes())
conf=ROOT/'core/config/lingtouch_defaults.conf';model=ROOT/'apps/android/app/src/main/assets/models/yolov8s_640x480.onnx'
if a.ort_jar:
 subprocess.run([str(javac),'-encoding','UTF-8','-cp',str(a.ort_jar),'-d',str(classes),*[str(source/f) for f in ['FindConfig.java','FindDetection.java','FindModel.java']],str(tools/'OrtReplay.java')],check=True)
 subprocess.run([str(java),'-cp',str(classes)+';'+str(a.ort_jar),'com.lingtouch.companion.OrtReplay',str(out),str(model),str(category),str(conf)],check=True)
else:
 for mode in ['prepare','decode']:
  if mode=='decode':subprocess.run([a.ort_python,'-B',str(tools/'replay_ort.py'),str(out),str(model)],check=True)
  subprocess.run([str(java),'-cp',str(classes),'com.lingtouch.companion.FindReplay',mode,str(out),str(category),str(conf)],check=True)

reference=a.reference or ROOT/'experiment_runs/find_v8s'/('eval_cup_001823' if a.target=='cup' and a.capture=='20261112_001823' else 'eval_banana' if a.target=='banana' and a.capture=='20261111_224657' else 'eval_'+a.target+'_'+a.capture)/'results.json'
if not reference.is_file():
 subprocess.run([sys.executable,'-B',str(ROOT/'perception/cs30/evaluate_find.py'),str(capture),'--target',a.target,'--weights',str(ROOT/'experiment_runs/find_v8s/yolov8s.pt'),'--native',str(ROOT/'build/find-host/find_cli.exe'),'--out',str(reference.parent)],check=True)
ref={f['image']:f for f in json.loads(reference.read_text(encoding='utf-8'))['frames']}
rows=[];max_score_error=0;max_box_error=0;max_range_error=0;cell_xor=0
for r in json.loads((out/'detections.json').read_text()):
 old=ref[r['image']];score_error=abs(r['max_score']-old['max_score']);max_score_error=max(max_score_error,score_error)
 assert len(r['boxes'])==len(old['boxes']),(r['image'],'box count')
 box_error=max((abs(x-y) for b,c in zip(r['boxes'],old['boxes']) for x,y in zip(b[:4],c)),default=0);max_box_error=max(max_box_error,box_error)
 assert score_error<1e-4 and box_error<.02,(r['image'],score_error,box_error)
 result={'ok':False,'cells':'0'*54}
 if r['boxes']:
  command=[str(ROOT/'build/find-host/find_cli.exe'),str(ROOT/'perception/cs30/calibration_0.bin'),str(capture/Path(r['image']).with_suffix('.depth.raw')),str(out/(Path(r['image']).stem+'.rgba')),*map(str,r['boxes'][0][:4]),'.05','1',str(int(category in [39,41])),str(category)]
  result=json.loads(subprocess.check_output(command).decode('utf-8'))
  previous=old['grids']['0'];assert result['ok']==previous['ok'];delta=abs(result['distance']-previous['distance']);max_range_error=max(max_range_error,delta)
  xor=sum(x!=y for x,y in zip(result['cells'],previous['cells']));cell_xor+=xor
  assert result['near']==previous['near'] and result['cell_m']==previous['cell_m'] and xor==0,(r['image'],result['distance'],xor)
  assert delta<1e-4,(r['image'],delta)
  print(r['image'],r['max_score'],result['distance'],result['near'],result['cells'].count('1'),flush=True)
 # Render a photo + the native shape for review; these grids are never shown in the app.
 im=cv2.imdecode(np.frombuffer((capture/r['image']).read_bytes(),np.uint8),cv2.IMREAD_COLOR)
 if r['boxes']:
  b=r['boxes'][0];cv2.rectangle(im,(round(b[0]),round(b[1])),(round(b[2]),round(b[3])),(0,160,255),2)
 canvas=np.full((480,1050,3),245,np.uint8);canvas[:,:640]=im
 for i,ch in enumerate(result['cells']):cv2.circle(canvas,(680+i%9*40,90+i//9*45),12,(0,130,230) if ch=='1' else (170,170,170),-1 if ch=='1' else 1)
 cv2.putText(canvas,r['image'],(660,35),0,.6,(40,40,40),1)
 cv2.putText(canvas,'range='+str(round(result.get('distance',0),3))+'m near='+str(result.get('near',False)),(650,410),0,.5,(40,40,40),1)
 cv2.imencode('.png',canvas)[1].tofile(out/(Path(r['image']).stem+'.png'))
 rows.append(dict(r,native=result,score_error=score_error,box_error=box_error))
summary={'capture':a.capture,'target':a.target,'model_sha256':hashlib.sha256(model.read_bytes()).hexdigest(),'runtime':json.loads((out/'runtime.json').read_text()),'frames':len(rows),'detected':sum(bool(r['boxes']) for r in rows),'max_score_error':max_score_error,'max_box_coordinate_error_px':max_box_error,'max_range_error_m':max_range_error,'cell_xor':cell_xor,'results':rows}
(out/'comparison.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2),encoding='utf-8')
print(json.dumps({k:v for k,v in summary.items() if k not in ['results','runtime']},indent=2))
