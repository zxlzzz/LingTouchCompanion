import os,sys,torch,numpy as np,zipfile,io,time,resource
from PIL import Image,ImageOps
from safetensors.torch import load
from transformers import GroundingDinoForObjectDetection as D,GroundingDinoConfig,BertTokenizerFast
tok=BertTokenizerFast(vocab_file='vocab.txt')
cfg=GroundingDinoConfig.from_json_file('config.json')
cfg.disable_custom_kernels=True
m=D(cfg).eval()
state=load(open(sys.argv[1],"rb").read())
ptr={v.data_ptr():k for k,v in m.state_dict().items() if k in state}
for k,v in m.state_dict().items():
 if k not in state: state[k]=state[ptr[v.data_ptr()]]
print(m.load_state_dict(state,strict=True))
del state
z=zipfile.ZipFile(sys.argv[2])
print(torch.__version__,torch.get_num_threads())
for mode in ['640','native','single']:
 for i,f in enumerate(sorted(z.namelist())):
  im=ImageOps.exif_transpose(Image.open(io.BytesIO(z.read(f)))).convert('RGB')
  w,h=im.size;s=640/max(w,h) if mode=='640' else min(800/min(w,h),1333/max(w,h))
  a=np.asarray(im.resize((int(w*s),int(h*s)),Image.Resampling.BILINEAR))
  pix=torch.tensor(a).permute(2,0,1).float()/255
  pix=(pix-torch.tensor([.485,.456,.406])[:,None,None])/torch.tensor([.229,.224,.225])[:,None,None]
  words=['key','glasses','power strip']
  for group in ([[u] for u in words] if mode=='single' else [words]):
   text='. '.join(group)+'.'
   tt=tok(text,return_tensors='pt')
   t=time.perf_counter()
   with torch.inference_mode():o=m(pixel_values=pix[None],**tt)
   ms=(time.perf_counter()-t)*1000
   start=1
   for u in group:
    end=start+len(tok.tokenize(u))
    scores=o.logits[0,:,start:end].sigmoid().amax(1)
    k=scores.argmax();x,y,b,h=o.pred_boxes[0,k].tolist()
    print(mode,i,u.replace(' ','_'),round(float(scores[k])*100,2),*[round(v,3) for v in (x-b/2,y-h/2,x+b/2,y+h/2)],round(ms),resource.getrusage(resource.RUSAGE_SELF).ru_maxrss)
    start=end+1
