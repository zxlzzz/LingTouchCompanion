import sys, trimesh, numpy as np
from trimesh.creation import box
from trimesh.remesh import subdivide_to_size
OUT = sys.argv[1] if len(sys.argv) > 1 else '.'
# mm. flat layout: x = side-strap direction, y = up (top-strap direction), z = thickness; z>=T is the head side
T, SLIT = 5.0, 1.5
BAR, WX, WY = 6.0, 12.0, 27.0          # side bar, side window (x), side window (y, = strap 25 + 2)
CX, CY = 48.0, 45.0                    # centre plate that carries the foam
TWY, TBAR, TRAIL, TWX = 12.0, 6.0, 5.0, 42.0   # top window depth / top bar / top rails / top window width
# foam retention (v3): frame wall on the head side with an inward lip, plus spikes on the floor
INSET = 1.0        # frame keeps this far from the strap windows
WALL_T, WALL_H = 2.0, 5.0              # frame wall thickness / height above plate
LIP, LIP_H = 2.0, 1.6                  # lip sticks inward LIP mm; underside is a 45deg slope from LIP_H below the top
SPIKE_R, SPIKE_H, SPIKE_P = 1.0, 3.0, 6.0   # spike base radius / height / pitch
R_IN = 90.0
L = 2*BAR + 2*WX + CX; H = CY + TWY + TBAR
def B(x0,x1,y0,y1,z0=0,z1=T):
    b = box(extents=[x1-x0,y1-y0,z1-z0]); b.apply_translation([(x0+x1)/2,(y0+y1)/2,(z0+z1)/2]); return b
D = lambda a,b: a.difference(b, engine='manifold')
U = lambda ms: trimesh.boolean.union(ms, engine='manifold')
hull = lambda p: trimesh.convex.convex_hull(np.array(p))
m = B(0,L,0,H)
TW0 = (L-TWX)/2
m = D(m, B(-1,TW0-TRAIL,CY,H+1)); m = D(m, B(TW0+TWX+TRAIL,L+1,CY,H+1))
yc = (CY-WY)/2
for x0 in (BAR, BAR+WX+CX): m = D(m, B(x0,x0+WX,yc,yc+WY))
m = D(m, B(TW0,TW0+TWX,CY,CY+TWY))
for x0 in (0, L-BAR): m = D(m, B(x0-0.1,x0+BAR+0.1,CY/2-SLIT/2,CY/2+SLIT/2))
m = D(m, B(L/2-SLIT/2,L/2+SLIT/2,CY+TWY-0.1,H+0.1))
# frame outline (outer) on the centre plate
fx0, fx1 = BAR+WX+INSET, BAR+WX+CX-INSET
fy0, fy1 = INSET, CY-INSET
z0, z1 = T-0.01, T+WALL_H
outer = B(fx0,fx1,fy0,fy1,z0,z1)
inner = B(fx0+WALL_T,fx1-WALL_T,fy0+WALL_T,fy1-WALL_T,z0-1,z1+1)
frame = D(outer, inner)
# lips: one sloped strip per side, triangle profile (flat top, 45deg underside)
ix0, ix1, iy0, iy1 = fx0+WALL_T, fx1-WALL_T, fy0+WALL_T, fy1-WALL_T
zt, zb = z1, z1-LIP_H
lips = []
for side in range(4):
    if side == 0:   # x0 side
        p = [[ix0,iy0,zt],[ix0,iy1,zt],[ix0,iy0,zb],[ix0,iy1,zb],[ix0+LIP,iy0,zt],[ix0+LIP,iy1,zt]]
    elif side == 1:
        p = [[ix1,iy0,zt],[ix1,iy1,zt],[ix1,iy0,zb],[ix1,iy1,zb],[ix1-LIP,iy0,zt],[ix1-LIP,iy1,zt]]
    elif side == 2:
        p = [[ix0,iy0,zt],[ix1,iy0,zt],[ix0,iy0,zb],[ix1,iy0,zb],[ix0,iy0+LIP,zt],[ix1,iy0+LIP,zt]]
    else:
        p = [[ix0,iy1,zt],[ix1,iy1,zt],[ix0,iy1,zb],[ix1,iy1,zb],[ix0,iy1-LIP,zt],[ix1,iy1-LIP,zt]]
    lips.append(hull(p))
# spikes: square pyramids on the floor, kept clear of the lip shadow so they print and the foam seats
spikes = []
xs = np.arange(ix0+LIP+3, ix1-LIP-3+1e-6, SPIKE_P); xs += ((ix1-LIP-3)-xs[-1])/2
ys = np.arange(iy0+LIP+3, iy1-LIP-3+1e-6, SPIKE_P); ys += ((iy1-LIP-3)-ys[-1])/2
for x in xs:
    for y in ys:
        r = SPIKE_R
        spikes.append(hull([[x-r,y-r,T-0.01],[x+r,y-r,T-0.01],[x+r,y+r,T-0.01],[x-r,y+r,T-0.01],[x,y,T+SPIKE_H]]))
m = U([m, frame] + lips + spikes)
assert m.is_watertight and len(m.split())==1, (m.is_watertight, len(m.split()))
flat = m.copy()
v,f = subdivide_to_size(m.vertices, m.faces, max_edge=1.2)
xc=L/2; Rout=R_IN+T
th=(v[:,0]-xc)/R_IN; d=Rout-v[:,2]
bent=trimesh.Trimesh(np.c_[xc+d*np.sin(th), v[:,1], Rout-d*np.cos(th)], f, process=True); bent.merge_vertices()
print('L,H,T',L,H,T,'watertight',bent.is_watertight,'vol',round(bent.volume),'bbox',bent.bounds.round(1).tolist(),
      'spikes',len(spikes),'opening',round(ix1-ix0-2*LIP,1),'x',round(iy1-iy0-2*LIP,1),'inside',round(ix1-ix0,1),'x',round(iy1-iy0,1))
bent.export(f'{OUT}/Head_Pad_Strap_Hub_v3.stl'); bent.export(f'{OUT}/Head_Pad_Strap_Hub_v3.3mf')
flat.export(f'{OUT}/flat_v3.stl')
