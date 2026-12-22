names=json.load(open('world14.json'))
for size in ['v8s','11s','11m']:
 with asset('yoloe-'+size+'-seg.pt') as path:m=YOLOE(path)
 m.model.eval();m.model.clip_model=enc
 for j,words in enumerate([('keys','pair of glasses','electrical outlet'),('key','eyeglasses','power strip'),('car key','glasses','extension socket'),('metal key','spectacles','extension cord'),('house key','reading glasses','power socket')]):
  names[0],names[7],names[9]=words
  m.set_classes(names.copy(),m.model.get_text_pe(names,cache_clip_model=True))
  for i in range(5):
   z=torch.from_numpy(np.load(f'frame{i}.npy'))
   t=time.perf_counter()
   with torch.no_grad():b=m.model(z)[0][0][0].numpy()
   ms=(time.perf_counter()-t)*1000
   assert b.shape==(50,8400),b.shape
   dx,dy=(0,80) if i==1 else (80,0)
   for c in (0,7,9):
    k=np.where((b[0]>=dx)&(b[0]<640-dx)&(b[1]>=dy)&(b[1]<640-dy),b[c+4],-1).argmax()
    x,y,w,h=b[:4,k]
    box=[(x-w/2-dx)/(640-2*dx),(y-h/2-dy)/(640-2*dy),(x+w/2-dx)/(640-2*dx),(y+h/2-dy)/(640-2*dy)]
    print(size,j,i,c,round(float(b[c+4,k])*100,3),*[round(float(u),3) for u in box],round(ms,1),names[c])
