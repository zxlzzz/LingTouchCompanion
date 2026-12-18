import glob,zipfile,io
from PIL import Image, ImageOps
z=zipfile.ZipFile('YOLOworld测试.zip')
def photos():
 for i,f in enumerate(sorted(z.namelist())):
  a=ImageOps.exif_transpose(Image.open(io.BytesIO(z.read(f)))).convert('RGB')
  yield i,a
