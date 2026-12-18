import os,subprocess,hashlib,torch,numpy as np,json,time,ultralytics,contextlib
from ultralytics import YOLOE
@contextlib.contextmanager
def asset(path):
 fd=os.memfd_create(path)
 try:
  subprocess.run(['curl','-fsSL','--retry','2','https://github.com/ultralytics/assets/releases/download/v8.3.0/'+path],stdout=fd,check=True)
  os.lseek(fd,0,0); print(path,hashlib.file_digest(open('/proc/self/fd/'+str(fd),'rb'),'sha256').hexdigest(),flush=True)
  os.symlink('/proc/self/fd/'+str(fd),path)
  try:yield path
  finally:os.unlink(path)
 finally:os.close(fd)
print(ultralytics.__version__,torch.__version__)
with asset('mobileclip_blt.ts'):
 from ultralytics.nn.text_model import build_text_model
 enc=build_text_model('mobileclip:blt',device='cpu')
 print('ready',flush=True)
 exec(open('ye_run.py').read())
