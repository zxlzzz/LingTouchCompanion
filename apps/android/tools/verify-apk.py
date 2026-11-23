"""Inspect the built APK without installing it."""
import argparse,hashlib,json,zipfile
from pathlib import Path
p=argparse.ArgumentParser();p.add_argument('apk',type=Path);a=p.parse_args();root=Path(__file__).resolve().parents[3]
with zipfile.ZipFile(a.apk) as z:
 names=z.namelist();model='assets/models/yolov8s_640x480.onnx'
 expected=root/'apps/android/app/src/main/assets/models/yolov8s_640x480.onnx'
 assert z.read(model)==expected.read_bytes(),'Wrong packaged model'
 for lib in ['liblingtouch_jni.so','libusb-1.0.so','libonnxruntime4j_jni.so']:
  blob=z.read('lib/arm64-v8a/'+lib);assert blob[:4]==b'\x7fELF' and blob[4]==2 and int.from_bytes(blob[18:20],'little')==183,lib
result={'apk':str(a.apk.resolve()),'bytes':a.apk.stat().st_size,'sha256':hashlib.sha256(a.apk.read_bytes()).hexdigest(),'model_sha256':hashlib.sha256(expected.read_bytes()).hexdigest(),'arm64_native_libraries':[n for n in names if n.startswith('lib/arm64-v8a/')]}
print(json.dumps(result,indent=2));out=root/'experiment_runs/find_android';out.mkdir(parents=True,exist_ok=True);(out/'apk-validation.json').write_text(json.dumps(result,indent=2))
