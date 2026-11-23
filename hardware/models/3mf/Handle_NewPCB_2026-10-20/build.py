"""Parametric PCB1_2 / Lenovo LD90-05 coaxial handle: lower tray, front cover
(cane mouth + module area + 45-degree slope), rear cover (grip + tail). The
tenons and how the shells stay shut come later (Hsinlung, 2026-11-05). Units mm; X cane-to-tail, Y board width, Z PCB
normal. Run with ../.runtime/structural-runtime/Scripts/python.exe -B.
Only writes to this directory. build.py also validates and exports both 3MFs.
"""
from pathlib import Path
import json, math, itertools, zipfile, hashlib, sys
import xml.etree.ElementTree as ET
import numpy as np
import manifold3d as md
import trimesh

# ---- FDM assembly clearances and fixed hardware dimensions, mm. ----
MODULE_SEATED_HEIGHT = 24.30
SOCKET_HEIGHT, MODULE_BASE_HEIGHT = 4.30, 3.40
ESP_LENGTH, ESP_WIDTH = 57.15, 27.94
ESP_FEMALE_HEIGHT, ESP_MALE_SPACER, ESP_PCB_THICKNESS = 8.50, 2.50, 1.60
ESP_TOP_HEIGHT = 4.0
PB_LENGTH, PB_WIDTH, PB_THICKNESS = 79.0, 36.0, 28.0  # Lenovo LD90-05 listing, nominal
# Capsule section: the long edges are rounded. From product photos only, so the
# reference takes a small radius; the shell follows it with PB_CLEAR all round.
PB_CORNER_R = 6.0
# Fold-out USB-C plug, flipped out through a side window to charge. The flip
# part sweeps through the wall, so the window is its folded outline: Hsinlung
# measured ~20 (along X) x 12 (along Z), plus 1 mm each side. Hsinlung: the
# window sits at the middle of the bank (both length and thickness), so it
# straddles the tray/cover split and is cut from both.
# Bank goes in display face up, plug at -Y.
PLUG_FLIP_LEN, PLUG_FLIP_W, PLUG_WIN_GAP = 20.0, 12.0, 1.0
PLUG_WIN_LEN, PLUG_WIN_H = PLUG_FLIP_LEN+2*PLUG_WIN_GAP, PLUG_FLIP_W+2*PLUG_WIN_GAP
PLUG_X_OFFSET, PLUG_Z_OFFSET, PLUG_WIN_R = 0.0, 0.0, 1.5
CONNECTOR_GAP, TAIL_LENGTH = 13.5, 10.5  # tail holds the rear lock behind the bank
FRONT_WALL_EXTENSION = 2.0
BOARD_SIDE_CLEAR, WINDOW_CLEAR, PB_CLEAR = .35, .35, .35
WALL, CANE_BORE_DIAMETER, CANE_INSERTION = 2.40, 25.0, 28.0
# Cane retention (Hsinlung 11/11): the cane's top cap is wider than the tube.
# The cap sits in a CANE_BORE_DIAMETER pocket at the bore bottom; the mouth
# narrows to NECK_D, so the closed shells trap the cap. In the cane section the
# tray/cover split rises to the cane axis so each shell holds half the cap.
# PLACEHOLDERS from a product photo; Hsinlung will measure cap length and tube
# diameter (25 is known to be larger than the cap).
CAP_POCKET_LEN = 16.0   # cap ~15 long + 1
NECK_D = 21.7           # tube ~21 + 0.7
STRAP_HOLE_R = 3.0      # one strap exit at the cap, on the split, -Y side
SW1_ACCESS_RADIUS = 2.5
FPC_SIZE = (20., 8., .15)
LEDGE_INNER_Y, LEDGE_DEPTH = 15.80, 1.30
SEAT_RADIUS, BOSS_RADIUS = 1.10, 1.10
# PCB hole locating: tray pad below the hole; the cover post ends in a short
# 45-degree cone whose surface meets the hole mouth, pressing the board onto
# the pad and centring the hole. The cone spans CONE_GAP either side of the
# board top; the post's flat end stays CONE_GAP above the board. CONE_PLAY lifts
# the whole post so board thickness and print error don't hold the cover open.
CONE_GAP, CONE_PLAY = .30, .10
SOLDER_RADIUS, TAIL_BELOW_PCB = .50, 1.80
FRONT_CAVITY_START = -.35

H=Path(__file__).resolve().parent; ROOT=H.parents[3]; M=H/'models'; M.mkdir(exist_ok=True)
PCB_TOP=1.6; STEP_BOARD_TOP=2.204; BOARD_L=135.89; BOARD_W=32.766
T=np.array([128.397,43.053,0.0])
FACE=PCB_TOP+MODULE_SEATED_HEIGHT
PB_X=BOARD_L+CONNECTOR_GAP
PB_Y=0.0
HARDWARE_CLEAR = 0.35
GRIP_BOTTOM = -7.75-HARDWARE_CLEAR-WALL  # C76 unchanged
GRIP_TOP = PCB_TOP+ESP_FEMALE_HEIGHT+ESP_MALE_SPACER+ESP_PCB_THICKNESS+ESP_TOP_HEIGHT+HARDWARE_CLEAR+WALL
AXIS=(GRIP_TOP+GRIP_BOTTOM)/2
PB_Z=AXIS
# The tail keeps the grip's height so each cover top and the tray floor stay
# one plane; the bank fits by thinning the tail wall instead.
BANK_WALL=(GRIP_TOP-GRIP_BOTTOM-PB_THICKNESS)/2-PB_CLEAR
assert BANK_WALL>=1.2,BANK_WALL
BANK_TOP=GRIP_TOP
BOTTOM=GRIP_BOTTOM
FPC_TOP=AXIS+18-WALL
# 45-degree slope from the module face down to the grip, entirely in the front
# cover; the cover-to-cover seam is the slope foot, ahead of the ESP.
U48_WINDOW_END=54.166  # asserted against window_specs() in build()
SLOPE_START=U48_WINDOW_END+WALL
SEAM=SLOPE_START+(FACE-GRIP_TOP)
ARRAY_W=BOARD_W+2*(.85+WALL)
# Existing manufactured holes, read directly from recorded EDA evidence.
EVIDENCE=ROOT/'.pcba-workflow/pcb1_2-recheck-20261018/live-check-evidence.json'
_evidence=json.loads(EVIDENCE.read_text(encoding='utf8'))
HOLE_IDS=['8a08118428949267','845a3a28dd9fe12d']
HOLES=[]
for _id in HOLE_IDS:
    _row=next(c for c in _evidence['physical_changes'] if c['id']==_id)
    _path=_row['new']['path'][0]
    HOLES.append((_path[1]*.0254+T[0],_path[2]*.0254+T[1]))
HOLE_RADIUS=.6 # Hsinlung confirmed 10/21
TAIL=PB_X+PB_LENGTH+TAIL_LENGTH
FRONT=-34.0-FRONT_WALL_EXTENSION
GRIP_W=BOARD_W+2*(BOARD_SIDE_CLEAR+WALL)
BAT_W=PB_WIDTH+2*(PB_CLEAR+BANK_WALL)

def box(a,b):
    a=np.array(a,float); b=np.array(b,float)
    return md.Manifold.cube(b-a).translate(a)
def cylinder(x,y,z,r,h,n=64):
    return md.Manifold.cylinder(h,r,circular_segments=n).translate((x,y,z))
def cx(x0,x1,y,z,r,n=128):
    return md.Manifold.cylinder(x1-x0,r,circular_segments=n).rotate((0,90,0)).translate((x0,y,z))
# Fixed maximum section envelope; the corner lands are cut inward.
ARC_STEPS=64
ARRAY_RADII=(13.47,3.21) # bottom, top; flat array face includes 0.80 mm window land
GRIP_RADII=(10.87,5.33)
# Bottom: inner corner = bank corner + PB_CLEAR. Top: capped at 7.4 so the cover's
# top-edge support ring stays under 1 mm tall (R(1-cos30)); corner gap still ~0.2.
BANK_RADII=(PB_CORNER_R+PB_CLEAR+BANK_WALL,7.4)

def rounded_section(w,h,z0,rb,rt=None):
    rt=rb if rt is None else rt
    assert rb+rt<h and 2*max(rb,rt)<w
    y=w/2;top=z0+h;points=[]
    for cy,cz,r,start in [(y-rb,z0+rb,rb,-90),(y-rt,top-rt,rt,0),
                           (-y+rt,top-rt,rt,90),(-y+rb,z0+rb,rb,180)]:
        for angle in np.radians(np.linspace(start,start+90,ARC_STEPS+1)):
            points.append((cy+r*math.cos(angle),cz+r*math.sin(angle)))
    return points

def loft(stations):
    v=[]
    for row in stations:
        x,w,bot,top,rb,*extra=row;rt=extra[0] if extra else rb
        v.extend((x,y,z) for y,z in rounded_section(w,top-bot,bot,rb,rt))
    f=[];n=4*(ARC_STEPS+1)
    for k in range(len(stations)-1):
        for j in range(n):
            a=k*n+j;b=k*n+(j+1)%n;c=(k+1)*n+(j+1)%n;d=(k+1)*n+j
            f.extend([(a,b,c),(a,c,d)])
    for j in range(1,n-1):
        f.append((0,j+1,j));f.append(((len(stations)-1)*n,(len(stations)-1)*n+j,(len(stations)-1)*n+j+1))
    tm=trimesh.Trimesh(v,f,process=True);tm.fix_normals()
    solid=md.Manifold(md.Mesh(np.array(tm.vertices,np.float32),np.array(tm.faces,np.uint32)))
    assert solid.status()==md.Error.NoError
    return solid

CANE=(36,GRIP_BOTTOM,AXIS+18,10,12)
ARRAY=(ARRAY_W,GRIP_BOTTOM,FACE,*ARRAY_RADII)
GRIP=(GRIP_W,GRIP_BOTTOM,GRIP_TOP,*GRIP_RADII)
BANK=(BAT_W,BOTTOM,BANK_TOP,*BANK_RADII)
INNER_CREASE=WALL*(math.sqrt(2)-1)  # inner slope creases sit this far ahead

def blend(a,b,u):
    q=u*u*(3-2*u); return [p+(r-p)*q for p,r in zip(a,b)]

def section_params(x,inner=False):
    """Outer (or WALL-offset inner) section at X: width, bottom, top, rb, rt."""
    if x<=-7: w,bot,top,rb,rt=CANE
    elif x<0: w,bot,top,rb,rt=blend(CANE,ARRAY,(x+7)/7)
    elif x<=SLOPE_START: w,bot,top,rb,rt=ARRAY
    elif x<SEAM:
        w,bot,_,rb,rt=blend(ARRAY,GRIP,(x-SLOPE_START)/(SEAM-SLOPE_START))
        top=FACE-(x-SLOPE_START)  # exact 45 degrees
    elif x<=122: w,bot,top,rb,rt=GRIP
    elif x<PB_X: w,bot,top,rb,rt=blend(GRIP,BANK,(x-122)/(PB_X-122))
    else: w,bot,top,rb,rt=BANK
    if not inner: return w,bot,top,rb,rt
    d=WALL
    if x>=PB_X: d=BANK_WALL
    elif x>122: d=blend((WALL,),(BANK_WALL,),(x-122)/(PB_X-122))[0]
    itop=top-d
    if SLOPE_START-INNER_CREASE-1e-9<=x<=SEAM:
        # Normal offset of the 45-degree roof keeps the full wall thickness.
        itop=min(FACE-d,max(GRIP_TOP-d,FACE-(x-SLOPE_START)-d*math.sqrt(2)))
    return w-2*d,bot+d,itop,rb-d,rt-d

def envelope_xs():
    xs=[FRONT,*np.linspace(-7,0,25),SLOPE_START-INNER_CREASE,*np.linspace(SLOPE_START,SEAM,25),
        SEAM-INNER_CREASE,*np.linspace(122,PB_X,25),TAIL]
    return sorted(set(round(float(x),9) for x in xs))

def envelope_stations(inner=False):
    return [(x,*section_params(x,inner)) for x in envelope_xs()]

def tube_envelope(inner=False):
    rows=envelope_stations(inner)
    if inner:  # open tail: the cavity runs 2 mm past the end
        rows[0]=(rows[0][0]+WALL,*rows[0][1:]);rows[-1]=(rows[-1][0]+2.0,*rows[-1][1:])
    return loft(rows)

def section_dimensions(x):
    w,bot,top,rb,rt=section_params(x)
    yz=np.array(rounded_section(w,top-bot,bot,rb,rt))
    perimeter=float(np.linalg.norm(yz-np.roll(yz,1,axis=0),axis=1).sum())
    return dict(x=x,width=w,height=top-bot,perimeter=perimeter,bottom=bot,top=top,bottom_outer_radius=rb,top_outer_radius=rt)

def arrays(m):
    mesh=m.to_mesh64(); return np.array(mesh.vert_properties[:,:3]),np.array(mesh.tri_verts)
def transform_body(bounds,d):
    x0,y0,x1,y1=bounds; a=math.radians(d['angle']); r=np.array([[math.cos(a),-math.sin(a)],[math.sin(a),math.cos(a)]])
    p=np.array([[x0,y0],[x1,y0],[x1,y1],[x0,y1]])@r.T+np.array([d['x'],d['y']])*.0254+T[:2]
    return p.min(0),p.max(0)

def native_references():
    if not (M/'native_positions.json').exists():
        import subprocess
        subprocess.run([sys.executable,'-B',str(H/'measure_sources.py')],check=True,stdout=subprocess.DEVNULL)
    native=json.loads((M/'native_positions.json').read_text()); comps=native['components']
    refs={}; visual={}; raw=np.load(M/'pcb_parts.npz'); idx=json.loads((M/'pcb_parts.json').read_text())
    # Keep exported component envelopes; ESP headers use specified 8.5 mm bodies.
    for p in idx:
        name=p['short']
        if name in ['J_ESP_R','J_ESP_L']: continue
        v=raw[p['key']+'_v'].astype(float)+T; f=raw[p['key']+'_f']
        # STEP stack-up is 2.204 thick, the ordered board 1.6: squash the board,
        # lower everything above it, leave the bottom side where it is.
        if name=='Board': v[:,2]*=PCB_TOP/STEP_BOARD_TOP
        else: v[v[:,2]>=1,2]-=STEP_BOARD_TOP-PCB_TOP
        # Reconcile the two moved components using the actual recorded centre and rotation.
        if name in ['C33','D3']:
            nc=np.array([-34.036,-43.180]) if name=='C33' else np.array([5.715,-29.845])
            c=(v.min(0)+v.max(0))/2
            rot=np.array([[0,-1],[1,0]]) if name=='C33' else np.array([[0,1],[-1,0]])
            v[:,:2]=(v[:,:2]-c[:2])@rot+nc+T[:2]
        visual[name]=(v,f)
        if name=='Board':
            # Add only the two already-manufactured holes to the older STEP reference.
            tm=trimesh.Trimesh(v,f,process=True)
            board=md.Manifold(md.Mesh(tm.vertices.astype(np.float32),tm.faces.astype(np.uint32)))
            assert board.status()==md.Error.NoError and board.volume()>6500
            for x,y in HOLES: board-=cylinder(x,y,-1,HOLE_RADIUS,PCB_TOP+2,96)
            refs[name]=board; visual[name]=arrays(board)
        elif name=='SW2':
            # Exact actuator instead of convex-hulling the empty space around it.
            refs[name]=md.Manifold.hull_points(v[v[:,0]<132.0])+box([133.89,3.438,PCB_TOP+2.5],[135.894,5.438,PCB_TOP+4.5])
        else: refs[name]=md.Manifold.hull_points(v)
    modbounds=[]
    for name in ['U31','U32','U33','U34','U35','U36','U37','U38','U39','U48']:
        d=comps[name]
        # Centre and keyed-base origin recovered from native pads, never STEP placeholder.
        # Footprint pad average = origin; supplier key-end extends 2.20 beyond pin 7.
        top0,top1=transform_body((-3,-4.1,3,4.1),d)
        base0,base1=transform_body((-3,.30+2.5*1.25+2.2-10.82,3,.30+2.5*1.25+2.2),d)
        m=box([*top0,PCB_TOP+SOCKET_HEIGHT],[*top1,FACE])
        m+=box([*base0,PCB_TOP+SOCKET_HEIGHT],[*base1,PCB_TOP+SOCKET_HEIGHT+MODULE_BASE_HEIGHT])
        refs[name]=m; visual[name]=arrays(m); modbounds.append((name,top0,top1))
        # Two individual socket strips in footprint-local coordinates.
        pads=sorted(native['module_pads'],key=lambda p:int(p['num']))
        for j,row in enumerate([pads[:6],pads[6:]]):
            px=np.mean([p['centerX'] for p in row])*.0254; py=np.mean([p['centerY'] for p in row])*.0254
            a,b=transform_body((px-1.125,py-4.16,px+1.125,py+4.16),d)
            refs[f'{name}_socket{j}']=box([*a,PCB_TOP],[*b,PCB_TOP+4.45]); visual[f'{name}_socket{j}']=arrays(refs[f'{name}_socket{j}'])
    # ESP rows locate its PCB; +/-1.905 end allowance from metric drawing.
    esp_z=PCB_TOP+ESP_FEMALE_HEIGHT+ESP_MALE_SPACER
    ecx=comps['J_ESP_R']['x']*.0254+T[0]
    ey=(comps['J_ESP_R']['y']+comps['J_ESP_L']['y'])/2*.0254+T[1]
    ex0=ecx-ESP_LENGTH/2
    refs['ESP_PCB']=box([ex0,ey-ESP_WIDTH/2,esp_z],[ex0+ESP_LENGTH,ey+ESP_WIDTH/2,esp_z+ESP_PCB_THICKNESS])
    refs['ESP_components']=box([ex0+1,ey-12.0,esp_z+ESP_PCB_THICKNESS],[ex0+ESP_LENGTH+.5,ey+12,esp_z+ESP_PCB_THICKNESS+ESP_TOP_HEIGHT])
    for j,ref in enumerate(['J_ESP_L','J_ESP_R']):
        y=comps[ref]['y']*.0254+T[1]
        refs[f'ESP_socket{j}']=box([ecx-27.94,y-1.25,PCB_TOP],[ecx+27.94,y+1.25,PCB_TOP+ESP_FEMALE_HEIGHT])
        refs[f'ESP_spacer{j}']=box([ecx-27.94,y-1.25,PCB_TOP+ESP_FEMALE_HEIGHT],[ecx+27.94,y+1.25,esp_z])
    for ref in ['J_ESP_L','J_ESP_R']:
        d=comps[ref]; y=d['y']*.0254+T[1]
        # 22 contacts at 2.54 pitch, same row centre as the supplied reference.
        for k in range(22):
            x=ecx+(k-10.5)*2.54
            refs[f'{ref}_tail{k}']=cylinder(x,y,-TAIL_BELOW_PCB,SOLDER_RADIUS,TAIL_BELOW_PCB)
    for name in ['U31','U32','U33','U34','U35','U36','U37','U38','U39','U48']:
        d=comps[name]
        for pad in native['module_pads']:
            px,py=pad['centerX']*.0254,pad['centerY']*.0254
            a,b=transform_body((px,py,px,py),d);x,y=a
            refs[f'{name}_tail{pad["num"]}']=cylinder(x,y,-TAIL_BELOW_PCB,SOLDER_RADIUS,TAIL_BELOW_PCB)
    # SW1 is the 25 mm TSA06131-250B532CA (maker drawing): 6.1 square body 3.5 high,
    # stem dia 3.2 up to 25 above the board. The STEP placeholder is a shorter switch.
    sx,sy=switch_center()
    refs['SW1']=box([sx-3.05,sy-3.05,PCB_TOP],[sx+3.05,sy+3.05,PCB_TOP+3.5])+cylinder(sx,sy,PCB_TOP+3.5-.01,1.6,21.51)
    visual['SW1']=arrays(refs['SW1'])
    pb=md.CrossSection([rounded_section(PB_WIDTH,PB_THICKNESS,-PB_THICKNESS/2,PB_CORNER_R)])
    refs['PowerBank']=pb.extrude(PB_LENGTH).rotate((90,0,90)).translate((PB_X,PB_Y,PB_Z))
    refs['FPC_antenna']=box([-4-FPC_SIZE[0],-FPC_SIZE[1]/2,FPC_TOP-FPC_SIZE[2]],[-4,FPC_SIZE[1]/2,FPC_TOP])
    for n,m in refs.items():
        if n not in visual: visual[n]=arrays(m)
    return refs,visual,modbounds

# ---- Twist-key joints (tested coupon: Handle_TwistKey_2026-10-27). A separate
# tenon slides along Y from the +Y side into a slot blind at the far side; a key
# goes in behind it and turns 90 degrees behind the lip. Key out hits the lip,
# tenon out hits the key, tenon in hits the blind end.
TENON_GAP=.10                # printed coupon: 0.1 per face "挺紧的", kept
FAR_SKIN,END_PLAY=2.0,.30
PUSH_HOLE_R,PUSH_HOLE_Z=2.0,1.4  # push-out hole; Z centres it on the middle V band
KEY_T,BAR_HALF,BAR_T,SHAFT_HALF,KNOB_HALF,KNOB_T=2.4,3.40,1.20,1.10,4.20,1.00
RECESS_R,RECESS_D,LIP_T,CHAMBER_R,CHAMBER_D,RELIEF_R=4.40,1.80,1.50,3.75,1.60,1.85
KNOB_SINK=.8
# Stop the key turning by itself without jamming it: its ridges run free in a
# floor groove and only ride over a short bump just before the locked angle.
AXIAL_GAP,RIDGE_R,RIDGE_H,GROOVE_D,GROOVE_W=.15,3.80,.25,.30,.80
RIDGE_W,BUMP_FROM,BUMP_TO=1.0,9.,20.
FRONT_J=dict(name='Front',x=-5.3,z=0.,kind='hourglass',lock=0.)
REAR_J=dict(name='Rear',x=PB_X+PB_LENGTH+5.4,z=0.,kind='hourglass',lock=0.)
MID_J=dict(name='Middle',x=SEAM,z=11.,kind='chevron',lock=0.)
JOINTS=[FRONT_J,MID_J,REAR_J]

def joint_profile(j,grow=0.):
    """Tenon section (local X,Z about the joint centre). Hourglass waist on the
    tray/cover split. Middle: a 45-degree V band across the cover seam, lowest at the
    seam: the covers print top down, so each slot roof must rise toward the seam."""
    if j['kind']=='hourglass':
        a,b,h=2.225,1.425,3.5
        pts=[(-a,-h),(a,-h),(b,0),(a,h),(-a,h),(-b,0)]
    else:
        a,lo,t=3.5,-.6,4.
        pts=[(-a,lo+a),(0,lo),(a,lo+a),(a,lo+t+a),(0,lo+t),(-a,lo+t+a)]
    cs=md.CrossSection([pts])
    return cs.offset(grow,md.JoinType.Miter,3.0) if grow else cs

def along_y(cs,x,z,y0,y1):
    return cs.extrude(y1-y0).rotate((90,0,0)).translate((x,y1,z))

def disc(r,teardrop=False):
    pts=[(r*math.cos(a),r*math.sin(a)) for a in np.linspace(0,2*math.pi,96,endpoint=False)]
    cs=md.CrossSection([pts])
    if teardrop:  # covers print top down: the roof of a hole is its -Z side
        cs=cs+md.CrossSection([[(-r/math.sqrt(2),-r/math.sqrt(2)),(r/math.sqrt(2),-r/math.sqrt(2)),(0,-r*math.sqrt(2))]])
    return cs

def joint_y(j):
    w=section_params(j['x'])[0]/2
    return dict(w=w,recess=w-RECESS_D,lip=w-RECESS_D-LIP_T,floor=w-RECESS_D-LIP_T-CHAMBER_D,far=-w+FAR_SKIN)

def joint_cut(j):
    y=joint_y(j);x,z=j['x'],j['z'];t=j['kind']=='chevron'
    cut=along_y(joint_profile(j,TENON_GAP),x,z,y['far'],y['w']+1)
    if t:  # the V band alone will not pass the bar upright: add a pointed entry
        h=BAR_HALF+.1;w=SHAFT_HALF+.2+.0
        w=KEY_T/2+.1
        cut+=along_y(md.CrossSection([[(-w,-h),(0,-h-w),(w,-h),(w,h),(-w,h)]]),x,z,y['lip']-.01,y['w']+1)
    cut+=along_y(disc(CHAMBER_R,t),x,z,y['floor'],y['lip'])
    cut+=along_y(disc(RELIEF_R,t),x,z,y['lip']-.01,y['w']+1)
    cut+=along_y(disc(RECESS_R,t),x,z,y['recess'],y['w']+1)
    # Ridge groove in the recess floor, with the bumps left standing.
    ring=disc(RIDGE_R+GROOVE_W/2)-disc(RIDGE_R-GROOVE_W/2)
    wedge=[]
    for mid in (j['lock'],j['lock']+180):
        for s in (1,-1):
            a0,a1=[math.radians(mid+s*d) for d in (BUMP_FROM,BUMP_TO)]
            if s<0:a0,a1=a1,a0
            wedge.append(md.CrossSection([[(0,0),(9*math.cos(a0),9*math.sin(a0)),(9*math.cos(a1),9*math.sin(a1))]]))
    bump=wedge[0]
    for k in wedge[1:]:bump=bump+k
    ring=ring-bump
    cut+=along_y(ring,x,z,y['recess']-GROOVE_D,y['recess']+.01)
    # Push-out hole through the closed end (Hsinlung 11/11): key out, then a pin
    # or anything round pushes the tenon back out of the open end. Smaller than
    # the tenon section, so the tenon still cannot leave this way.
    pc=disc(PUSH_HOLE_R,t).translate((0,PUSH_HOLE_Z if t else 0.))
    cut+=along_y(pc,x,z,-y['w']-1,y['far']+.01)
    return cut

def joint_bosses(j,outer):
    """Material for the slot and key where the wall is thin. Tray bosses run to the
    floor and cover bosses to the roof with 45-degree undersides: no support."""
    y=joint_y(j);x,z=j['x'],j['z'];out=[]
    near=y['floor']-4.0;far=abs(y['far'])-4.0
    if j['kind']=='hourglass':
        x0,x1=PB_X+PB_LENGTH+PB_CLEAR,TAIL
        for sign,yin in ((1,near),(-1,far)):
            for k in (1,-1):  # k=-1 tray, k=1 cover
                r=RECESS_R+.3;wy=y['w']+1
                poly=[(yin,0),(wy,0),(wy,k*(r+wy-yin)),(yin,k*r)]
                if k<0:poly=poly[::-1]
                cs=md.CrossSection([[(p,q) for p,q in poly]])
                m=cs.extrude(x1-x0).rotate((90,0,90)).translate((x0,0,0))
                if sign<0:m=m.mirror((0,1,0))
                out.append(m^outer)
    else:
        x0,x1=x-RECESS_R-.6,x+RECESS_R+.6
        for yy in ((near,y['w']+1),(-y['w']-1,-far)):
            out.append(box([x0,yy[0],z-RECESS_R*math.sqrt(2)-.4],[x1,yy[1],FACE+1])^outer)
    return out

def make_tenon(j):
    y=joint_y(j)
    return along_y(joint_profile(j),j['x'],j['z'],y['far']+END_PLAY,y['floor'])

def make_key(j,angle=None,seat=0.,ridges=True):
    """Key in place; angle is measured from the locked position."""
    y=joint_y(j);angle=0. if angle is None else angle
    r=lambda a,b:md.CrossSection.square((2*a,2*b),center=True)
    bar1=y['lip']-AXIAL_GAP
    knob0=y['recess']
    def piece(a,b,y0,y1): return r(a,b).extrude(y1-y0).rotate((90,0,0)).translate((0,y1,0))
    m=piece(BAR_HALF,KEY_T/2,bar1-BAR_T,bar1)+piece(SHAFT_HALF,KEY_T/2,bar1-.01,knob0+.01)+piece(KNOB_HALF,KEY_T/2,knob0,knob0+KNOB_T)
    if ridges:
        for s in (1,-1):
            q=md.CrossSection([[(RIDGE_R-.1,-RIDGE_H),(RIDGE_R+.1,-RIDGE_H),(RIDGE_R+.25,.05),(RIDGE_R-.25,.05)]]).extrude(RIDGE_W).translate((0,knob0,-RIDGE_W/2))
            m+=q if s>0 else q.mirror((1,0,0))
    return m.rotate((0,-(j['lock']+angle),0)).translate((j['x'],seat,j['z']))

def window_specs(mb):
    regular=[v for v in mb if v[0]!='U48']
    rows={}
    for n,a,b in regular:rows.setdefault(round(float((a[1]+b[1])/2),4),[]).append((n,a,b))
    groups=[rows[k] for k in sorted(rows)]+[[v for v in mb if v[0]=='U48']]
    return [dict(names=[v[0] for v in group],
                 a=(np.min([v[1] for v in group],axis=0)-WINDOW_CLEAR).tolist(),
                 b=(np.max([v[2] for v in group],axis=0)+WINDOW_CLEAR).tolist()) for group in groups]

def switch_center():
    d=json.loads((M/'native_positions.json').read_text())['components']['SW1']
    return np.array([d['x'],d['y']])*.0254+T[:2]


def build():
    refs,visual,mb=native_references()
    outer=tube_envelope(); cavity=tube_envelope(True)
    cavity=cavity^box([FRONT_CAVITY_START,-100,-100],[TAIL+3,100,100])
    # PB is directly surrounded by the shell, with 0.35 mm nominal assembly clearance.
    # Cane bore: neck at the mouth, cap pocket at the bottom.
    xb=FRONT+CANE_INSERTION; xp=xb-CAP_POCKET_LEN
    cane=cx(FRONT-1,xp+.01,0,AXIS,NECK_D/2)+cx(xp,xb,0,AXIS,CANE_BORE_DIAMETER/2)
    shell=outer-cavity-cane
    # Strap exit: one hole through the -Y wall at the cap, centred on the split.
    shell=shell-md.Manifold.cylinder(30,STRAP_HOLE_R,circular_segments=64).rotate((90,0,0)).translate(((xp+xb)/2,0,AXIS))
    # Split at the cane axis ahead of the bore bottom, at Z=0 behind it.
    lowbox=box([-100,-100,-100],[400,100,0])+box([-100,-100,-1],[xb,100,AXIS])
    low=shell^lowbox
    up=shell-lowbox

    # Continuous long-edge ledges at PCB bottom Z=0; the underside runs back
    # into the wall at 45 degrees instead of overhanging flat.
    for sign in [-1,1]:
        y0=LEDGE_INNER_Y
        ledge=md.CrossSection([[(y0,0),(y0,-LEDGE_DEPTH),(y0+4,-LEDGE_DEPTH-4),(y0+4,0)]]).extrude(BOARD_L).rotate((90,0,90))
        low+=(ledge if sign>0 else ledge.mirror((0,1,0)))^outer
    for x,y in HOLES:
        low+=cylinder(x,y,GRIP_BOTTOM+1,SEAT_RADIUS,-GRIP_BOTTOM-1)
        yy=sorted([y,math.copysign(25,y)])
        low+=box([x-.65,yy[0],GRIP_BOTTOM+1],[x+.65,yy[1],0])^outer
        # Tray pad carries the board; the cover post ends in a cone at the hole.
        stop_z=PCB_TOP+CONE_PLAY+CONE_GAP
        up+=cylinder(x,y,stop_z,BOSS_RADIUS,FACE-stop_z)
        up+=md.Manifold.cylinder(2*CONE_GAP+.05,HOLE_RADIUS-CONE_GAP,HOLE_RADIUS+CONE_GAP+.05,circular_segments=64).translate((x,y,PCB_TOP+CONE_PLAY-CONE_GAP))  # .05 runs into the post so they fuse
        up+=box([x-.65,yy[0],stop_z],[x+.65,yy[1],FACE])^outer
        if x<FRONT_CAVITY_START+BOSS_RADIUS+1:
            # Front hole: the posts sit next to the wall behind the cane bore;
            # fill the narrow gap between post, that wall and the side wall.
            ya=sorted([y-math.copysign(BOSS_RADIUS,y),math.copysign(25,y)])
            low+=box([FRONT_CAVITY_START-.01,ya[0],GRIP_BOTTOM+1],[x,ya[1],0])^outer
            up+=box([FRONT_CAVITY_START-.01,ya[0],stop_z],[x,ya[1],FACE])^outer
        if x>100:
            # The slanted web meets the post at its edge, leaving no spike.
            web=md.CrossSection([[(x-8,18.5),(x,abs(y)-BOSS_RADIUS),(x+.65,abs(y)),(x+.65,25),(x-8,25)]]).extrude(FACE-GRIP_BOTTOM).translate((0,0,GRIP_BOTTOM))
            if y<0:web=web.mirror((0,1,0))
            web=web^outer
            low+=web^box([-100,-100,-100],[400,100,0])
            up+=web^box([-100,-100,stop_z],[400,100,100])

    # Two compact side stops retain the PB front end without a full cross-wall.
    for sign in [-1,1]:
        stop=md.CrossSection([[(PB_X-4.,-PB_WIDTH/2-1.25),(PB_X-PB_CLEAR,-PB_WIDTH/2-1.25),(PB_X-PB_CLEAR,-PB_WIDTH/2+1.)]]).extrude(BANK_TOP-BOTTOM).translate((0,0,BOTTOM))
        if sign>0:stop=stop.mirror((0,1,0))
        stop=stop^outer
        low+=stop^box([-100,-100,-100],[400,100,0])
        up+=stop^box([-100,-100,0],[400,100,100])
    for j in JOINTS:
        if j['name']=='Front':continue
        for m in joint_bosses(j,outer):
            if j['name']=='Rear' and m.bounding_box()[2]<-.01: low+=m
            else: up+=m
    windows=window_specs(mb)
    assert abs(windows[-1]['b'][0]-U48_WINDOW_END)<.001 and windows[-1]['names']==['U48']
    for opening in windows:
        up-=box([*opening['a'],PCB_TOP+SOCKET_HEIGHT],[*opening['b'],FACE+2])
    sx,sy=switch_center()
    up-=cylinder(sx,sy,PCB_TOP+9.396,SW1_ACCESS_RADIUS,FACE-PCB_TOP-9.396+2)
    # Antenna recess, no external opening: flat face for the FPC at FPC_TOP,
    # two 45-degree sides meeting below, opening into the cane bore and the cavity.
    up-=md.CrossSection([[(0,FPC_TOP-5),(5,FPC_TOP),(-5,FPC_TOP)]]).extrude(24.8).rotate((90,0,90)).translate((-25,0,0))
    low=low^outer;up=up^outer
    # Charging window for the bank's fold-out plug, through the -Y tail wall.
    xc=PB_X+PB_LENGTH/2+PLUG_X_OFFSET
    zc=PB_Z+PLUG_Z_OFFSET
    assert BOTTOM+WALL<zc-PLUG_WIN_H/2 and zc+PLUG_WIN_H/2<BANK_TOP-WALL
    win=md.CrossSection([rounded_section(PLUG_WIN_LEN,PLUG_WIN_H,zc-PLUG_WIN_H/2,PLUG_WIN_R)])
    win=win.extrude(BAT_W).rotate((90,0,0)).translate((xc,-PB_WIDTH/2+1,0))
    up-=win;low-=win
    for j in JOINTS:
        c=joint_cut(j);low-=c;up-=c
    printed={'Tray':low,'Front_cover':up^box([-100,-100,-1],[SEAM,100,100]),
             'Rear_cover':up^box([SEAM,-100,-1],[400,100,100])}
    for j in JOINTS:
        printed[j['name']+'_tenon']=make_tenon(j);printed[j['name']+'_key']=make_key(j)
    printed={n:m.as_original().simplify(.00001) for n,m in printed.items()}
    # Regularize coincident boolean vertices before exchange-file round trips.
    # Removing the resulting zero-area triangles preserves the solid boundary.
    for name,m in printed.items():
        vertices,faces=arrays(m)
        mesh=trimesh.Trimesh(vertices,faces,process=False)
        mesh.merge_vertices(digits_vertex=5)
        mesh.update_faces(mesh.nondegenerate_faces());mesh.update_faces(mesh.unique_faces())
        mesh.remove_unreferenced_vertices()
        assert mesh.is_watertight and mesh.is_winding_consistent,name
        repaired=md.Manifold(md.Mesh64(mesh.vertices,mesh.faces.astype(np.uint64)))
        assert repaired.status()==md.Error.NoError and abs(repaired.volume()-m.volume())<.00001
        printed[name]=repaired

    dims=dict(axis_z=AXIS,split_z=0,cover_seam_x=SEAM,slope_x=[SLOPE_START,SEAM],
              slope_z=[FACE,GRIP_TOP],body_length=TAIL-FRONT,
              grip_section=[GRIP_W,GRIP_TOP-GRIP_BOTTOM],tail_section=[BAT_W,BANK_TOP-BOTTOM],
              sections={n:section_dimensions(x) for n,x in [('array',34),('grip',90),('power_bank',175)]},
              pb_body_x=[PB_X,PB_X+PB_LENGTH],bank_wall=BANK_WALL,windows=windows,
              switch_center=switch_center().tolist(),switch_diameter=2*SW1_ACCESS_RADIUS)
    return printed,refs,visual,dims


def write3mf(path,objects,transforms=None):
    ns='http://schemas.microsoft.com/3dmanufacturing/core/2015/02'; q='{'+ns+'}'; ET.register_namespace('',ns)
    root=ET.Element(q+'model',unit='millimeter',**{'xml:lang':'en-US'})
    ET.SubElement(root,q+'metadata',name='Title').text='PCB1_2 handle / tray, covers, tenons, keys'
    resources=ET.SubElement(root,q+'resources'); build=ET.SubElement(root,q+'build')
    config=ET.Element('config')
    if transforms:
        ET.SubElement(root,q+'metadata',name='Application').text='BambuStudio-02.07.01.62'
        ET.SubElement(root,q+'metadata',name='BambuStudio:3mfVersion').text='1'

    colors=['#406B7B','#EBEEE9','#D5A64B','#D5A64B','#219050','#263740','#777777']
    bas=ET.SubElement(resources,q+'basematerials',id='9000')
    for j,c in enumerate(colors): ET.SubElement(bas,q+'base',name=str(j),displaycolor=c+'FF')
    for i,(name,v,f,color) in enumerate(objects,1):
        ob=ET.SubElement(resources,q+'object',id=str(i),type='model',name=name,pid='9000',pindex=str(color))
        me=ET.SubElement(ob,q+'mesh'); vs=ET.SubElement(me,q+'vertices'); fs=ET.SubElement(me,q+'triangles')
        for p in v: ET.SubElement(vs,q+'vertex',x=f'{p[0]:.9f}',y=f'{p[1]:.9f}',z=f'{p[2]:.9f}')
        for t in f: ET.SubElement(fs,q+'triangle',v1=str(t[0]),v2=str(t[1]),v3=str(t[2]))
        if transforms:
            parent_id=100+i
            parent=ET.SubElement(resources,q+'object',id=str(parent_id),type='model',name=name)
            components=ET.SubElement(parent,q+'components')
            ET.SubElement(components,q+'component',objectid=str(i))
            objconfig=ET.SubElement(config,'object',id=str(parent_id))
            ET.SubElement(objconfig,'metadata',key='name',value=name)
            ET.SubElement(objconfig,'metadata',key='extruder',value='1')
            normal=ET.SubElement(objconfig,'part',id=str(i),subtype='normal_part')
            ET.SubElement(normal,'metadata',key='name',value=name)
            ET.SubElement(normal,'metadata',key='matrix',value='1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1')
            ET.SubElement(build,q+'item',objectid=str(parent_id))
        else:ET.SubElement(build,q+'item',objectid=str(i))
    with zipfile.ZipFile(path,'w',zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml','<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/></Types>')
        z.writestr('_rels/.rels','<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Target="/3D/3dmodel.model" Id="rel0" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>')
        if transforms:
            z.writestr('Metadata/model_settings.config',ET.tostring(config,encoding='utf-8',xml_declaration=True))
            settings={}
            for profile in ['h2c_machine.json','h2c_process.json','h2c_pla.json']:
                settings.update(json.loads((M/profile).read_text(encoding='utf8')))
            z.writestr('Metadata/project_settings.config',json.dumps(settings))
        z.writestr('3D/3dmodel.model',ET.tostring(root,encoding='utf-8',xml_declaration=True))

# Specified bed faces: tray floor down; both covers top face down (half turn
# about the long axis, no tilt). Rows: tray / two covers.
# Tenons lie on a flat side; the middle one stands on its end face.
FLAT_MID=np.array([[0.,0,1],[0,1,0],[-1,0,0]])
PRINT_ROTATION={'Tray':np.eye(3),'Front_cover':np.diag([1.,-1,-1]),'Rear_cover':np.diag([1.,-1,-1]),
                'Front_tenon':np.eye(3),'Rear_tenon':np.eye(3),'Middle_tenon':FLAT_MID,
                'Front_key':np.eye(3),'Rear_key':np.eye(3),'Middle_key':np.eye(3)}
PRINT_ROWS=[['Tray'],['Front_cover','Rear_cover'],['Front_tenon','Middle_tenon','Rear_tenon','Front_key','Middle_key','Rear_key']]
COLOR={'Tray':0,'Front_cover':1,'Rear_cover':1,'Front_tenon':2,'Middle_tenon':2,'Rear_tenon':2,'Front_key':3,'Middle_key':3,'Rear_key':3}

def main():
    parts,refs,visual,dims=build(); report={'dimensions_mm':dims,'print_parts':{},'collisions_mm3':[]}
    printobjs={}; asmobjs=[]; transforms={}; y=10
    for row in PRINT_ROWS:
        x=10; depth=0
        for name in row:
            m=parts[name]; v,f=arrays(m); tm=trimesh.Trimesh(v,f,process=False)
            assert tm.is_watertight and tm.is_winding_consistent and tm.volume>0,name
            assert len(m.decompose())==1,(name,'disconnected bodies',len(m.decompose()))
            rotation=PRINT_ROTATION[name]
            pv=v@rotation.T
            translation=-pv.min(0)+np.array([x,y,0]);pv=pv+translation
            transforms[name]={"rotation":rotation.tolist(),"translation":translation.tolist()}
            x=pv[:,0].max()+12; depth=max(depth,pv[:,1].max())
            printobjs[name]=(name,pv,f,COLOR[name])
            report['print_parts'][name]={'volume_mm3':round(m.volume(),2),'print_extents_mm':np.ptp(pv,axis=0).round(3).tolist(),'one_watertight_body':True,'print_bounds_mm':[pv.min(0).tolist(),pv.max(0).tolist()]}
        y=depth+12
    printobjs=[printobjs[n] for n in parts]
    for name,m in parts.items():
        v,f=arrays(m);asmobjs.append((name,v,f,COLOR[name]))
    for n,(v,f) in visual.items():
        c=4 if n in ['Board','ESP_PCB'] else 6 if n=='PowerBank' else 5
        asmobjs.append((n,v,f,c))
    # All shell / hardware checks use conservative solids, not rendered images.
    for pn,p in parts.items():
        for rn,r in refs.items():
            vol=(p^r).volume()
            if vol>0.005: report['collisions_mm3'].append([pn,rn,round(vol,4)])
    for (an,a),(bn,b) in itertools.combinations(parts.items(),2):
        vol=(a^b).volume()
        if vol>.005:report['collisions_mm3'].append([an,bn,round(vol,4)])
    report['print_transforms']=transforms
    report['plate_max_mm']=np.vstack([x[1] for x in printobjs]).max(0).round(3).tolist()
    assert report['plate_max_mm'][0]<330 and report['plate_max_mm'][1]<320
    # Nominal contacts are zero-volume boundaries.
    report['intentional_interfaces']=['PCB bottom on ledges/pads Z=0','cover-post cone on the PCB hole mouth; post end 0.40 above board, cone 0.10 above the mouth']
    report['nominal_clearances_mm']={'pcb_side':BOARD_SIDE_CLEAR,'module_window':WINDOW_CLEAR,'bank':PB_CLEAR,'post_end_above_board':CONE_GAP+CONE_PLAY,'cone_above_hole_mouth':CONE_PLAY}
    report['source_sha256']={str(p.relative_to(ROOT)):hashlib.sha256(p.read_bytes()).hexdigest() for p in [ROOT/'.pcba-workflow/pcb1_2-review-20261018/PCB1_2_review.step',H/'references/Braille_Module_Reference.pdf',H/'references/PCB1_2_module_socket_measurements.json',EVIDENCE]}
    (M/'verification.json').write_text(json.dumps(report,indent=2),encoding='utf8')
    assert not report['collisions_mm3'],'Unwanted hardware/shell interference; see models/verification.json'
    # Only Bambu's native exporter may replace the public print project.
    # This hand-written archive is an intermediate input, never a deliverable.
    write3mf(M/'Handle_Print_Input.3mf',printobjs,transforms);write3mf(H/'Handle_Assembly.3mf',asmobjs)
    # Re-import the exact delivered archive; validate printable object meshes and position.
    scene=trimesh.load(M/'Handle_Print_Input.3mf',force='scene')
    for name,tm in scene.geometry.items():
        assert tm.is_watertight and tm.volume>0,name
    print(json.dumps(report,indent=2))
if __name__=='__main__': main()








