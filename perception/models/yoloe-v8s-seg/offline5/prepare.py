import numpy as np
from photos import photos
for i,img in photos():
 w,h=img.size; im=np.asarray(img)
 s=640/max(h,w);dx,dy=(640-w*s)/2,(640-h*s)/2
 y,x=np.floor((np.indices((640,640))+.5-np.array([dy,dx])[:,None,None])/s).astype(int)
 a=im[y.clip(0,h-1),x.clip(0,w-1),:3];a[(x<0)|(x>=w)|(y<0)|(y>=h)]=114
 z=np.ascontiguousarray(a.transpose(2,0,1)[None],np.float32)/255
 np.save(f"frame{i}",z)
