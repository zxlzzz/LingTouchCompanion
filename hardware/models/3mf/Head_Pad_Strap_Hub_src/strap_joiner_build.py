import trimesh, numpy as np
from trimesh.creation import box
# mm. x = pull direction, y = strap width, z = thickness (prints flat)
BAR, WX, RAIL, WY, T, SLIT = 6.0, 12.0, 5.0, 27.0, 4.0, 1.5
L = 3*BAR + 2*WX
W = WY + 2*RAIL
def B(x0,x1,y0,y1):
    b = box(extents=[x1-x0, y1-y0, T]); b.apply_translation([(x0+x1)/2,(y0+y1)/2,T/2]); return b
m = B(0,L,0,W)
# two windows
for x0 in (BAR, 2*BAR+WX):
    m = m.difference(B(x0,x0+WX,RAIL,RAIL+WY), engine='manifold')
# slit in each outer bar, centered on strap width, full through
yc = W/2
for x0 in (0, L-BAR):
    m = m.difference(B(x0-0.1,x0+BAR+0.1,yc-SLIT/2,yc+SLIT/2), engine='manifold')
assert m.is_watertight
m.export('/home/claude/out/Strap_Joiner.stl')
m.export('/home/claude/out/Strap_Joiner.3mf')
print(L,W,T,m.volume, len(m.split()))
