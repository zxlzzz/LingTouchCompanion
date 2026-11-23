"""Load original checkpoints offline without importing training/cloud clients."""
import os, sys, types, zipfile
from pathlib import Path

def prepare():
    root=Path(__file__).resolve().parents[3]
    local=Path.home()/'Desktop/cs30_feasibility/model_downloads'
    packages=root/'build/find-python';packages.mkdir(parents=True,exist_ok=True)
    for wheel,check in [('ultralytics-8.3.0-py3-none-any.whl','ultralytics/__init__.py'),('onnx-1.16.2-cp311-cp311-win_amd64.whl','onnx/__init__.py')]:
        if not (packages/check).exists():
            with zipfile.ZipFile(local/wheel) as z:z.extractall(packages)
    sys.path.insert(0,str(packages))
    sys.path.append('D:/anaconda/Lib/site-packages')
    sys.path.append(str(local/'python_packages'))
    os.environ.setdefault('YOLO_CONFIG_DIR',str(root/'build/find-yolo-config'))
    package=types.ModuleType('ultralytics');package.__path__=[str(packages/'ultralytics')];package.__version__='8.3.0'
    sys.modules['ultralytics']=package

def load(weights):
    import torch
    return torch.load(weights,map_location='cpu',weights_only=False)['model'].cpu().float().eval()
