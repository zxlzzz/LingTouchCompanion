"""Offline ONNX CPU runtime stage. Run with an environment containing onnxruntime + numpy."""
import argparse,json,time
from pathlib import Path
import numpy as np
import onnxruntime as ort
p=argparse.ArgumentParser();p.add_argument('directory',type=Path);p.add_argument('model',type=Path);a=p.parse_args()
o=ort.SessionOptions();o.intra_op_num_threads=4;o.inter_op_num_threads=1
o.execution_mode=ort.ExecutionMode.ORT_SEQUENTIAL;o.graph_optimization_level=ort.GraphOptimizationLevel.ORT_ENABLE_ALL
s=ort.InferenceSession(str(a.model),sess_options=o,providers=['CPUExecutionProvider'])
assert s.get_inputs()[0].shape==[1,3,480,640]
times=[]
for f in sorted(a.directory.glob('*.input.f32')):
 x=np.fromfile(f,dtype='<f4').reshape(1,3,480,640);start=time.perf_counter();y=s.run(None,{s.get_inputs()[0].name:x})[0];times.append((time.perf_counter()-start)*1000)
 assert y.shape==(1,84,6300);y.astype('<f4').tofile(f.with_name(f.name.replace('.input.f32','.output.f32')))
 print(f.name,flush=True)
(a.directory/'runtime.json').write_text(json.dumps({'runtime':ort.__version__,'provider':s.get_providers(),'threads':4,'times_ms':times,'median_ms':float(np.median(times))},indent=2))
