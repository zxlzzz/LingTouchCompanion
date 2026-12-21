"""Blender background stills from EnclosedArray.blend. See MACRO.md."""

import argparse
import json
import random
import sys
from math import sin, cos, radians
from pathlib import Path

import bpy
from mathutils import Vector

parser = argparse.ArgumentParser()
parser.add_argument("--layout", choices=["9x10", "9x6"], default="9x6")
parser.add_argument("--out", type=Path, required=True)
parser.add_argument("--preview", action="store_true")
parser.add_argument("--save-blend", action="store_true")
parser.add_argument("--view", choices=list("ABC"))
parser.add_argument("--pattern", type=Path)
args = parser.parse_args(
    sys.argv[sys.argv.index("--") + 1 :] if "--" in sys.argv else []
)
s = bpy.context.scene
out = args.out.resolve()
out.mkdir(parents=True, exist_ok=True)
compact = args.layout == "9x6"
if args.pattern and not compact:
    parser.error("--pattern requires 9x6")
pattern = (
    json.loads(args.pattern.read_text(encoding="utf-8-sig"))
    if args.pattern
    else {
        "main": [
            "000000000",
            "000000000",
            "000001100",
            "000001111",
            "000110111",
            "000110111",
        ],
        "signal": ["011", "011"],
    }
)
for key, h, w in [("main", 6, 9), ("signal", 2, 3)]:
    rows = pattern.get(key)
    if (
        not isinstance(rows, list)
        or len(rows) != h
        or any(
            not isinstance(row, str) or len(row) != w or set(row) - set("01")
            for row in rows
        )
    ):
        parser.error(f"{key} requires {h} binary strings of length {w}")


def compact_layout():
    # Fill unused sections of the original three slots without stretching
    # the triangulated cover around the round button.
    cover = s.objects["Enclosure_cover"]
    cover.modifiers.clear()
    # The original UVs stop at the openings. Share one continuous finish.
    ivory = bpy.data.materials.new("Macro ivory")
    ivory.use_nodes = True
    shader = ivory.node_tree.nodes.get("Principled BSDF")
    shader.inputs["Base Color"].default_value = (0.78, 0.73, 0.65, 1)
    cover.material_slots[0].material = ivory
    for x, width, end in [(-11, 10, -16), (0, 9, -9.75), (11, 10, -16)]:
        start = -3.25
        bpy.ops.mesh.primitive_cube_add(
            size=1, location=(x * 0.001, (start + end) * 0.0005, 0.0535)
        )
        bridge = bpy.context.object
        bridge.name = "Slot insert"
        bridge.dimensions = (width * 0.001, (start - end) * 0.001, 0.002)
        bridge.data.materials.append(cover.active_material)
    for i in (10, 11, 12, 13, 15):
        root = s.objects[f"Module_{i:02}"]
        for obj in [*root.children_recursive, root]:
            bpy.data.objects.remove(obj, do_unlink=True)
    dots = [o for o in s.objects if "_Dot_" in o.name]
    if len(dots) != 60:
        raise ValueError("Expected 54 main and 6 signal pins")


def raised(o):
    r, c = o["grid_row"], o["grid_column"]
    if not compact:
        return (r, c) in [
            (4, 3),
            (4, 4),
            (5, 3),
            (5, 4),
            (6, 6),
            (6, 7),
            (7, 6),
            (7, 7),
        ]
    if r < 6:
        return pattern["main"][r][c] == "1"
    assert r in (8, 9) and 3 <= c <= 5
    return pattern["signal"][r - 8][c - 3] == "1"


s.render.engine = "CYCLES"
s.cycles.device = "CPU"
s.cycles.samples = 64
s.cycles.max_bounces = 5
s.cycles.use_denoising = True
s.cycles.denoiser = "OPENIMAGEDENOISE"
s.render.use_motion_blur = False
s.render.resolution_percentage = 100
s.render.resolution_x = 1920
s.render.resolution_y = 1080
s.render.image_settings.file_format = "PNG"
s.render.image_settings.color_depth = "8"
s.render.use_persistent_data = True

table = bpy.data.materials["Neutral grey matte tabletop"]
nt = table.node_tree
sh = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")
for l in list(sh.inputs[0].links):
    nt.links.remove(l)
sh.inputs[0].default_value = (0.011, 0.022, 0.043, 1)
sh.inputs["Roughness"].default_value = 0.54
key = bpy.data.objects["Directional window"]
key.data.color = (0.88, 0.94, 1.0)
s.view_settings.exposure = 0.13
s.cycles.seed = 7
random.seed(108)
if args.preview:
    s.cycles.device = "CPU"
    s.cycles.samples = 3
    s.render.resolution_percentage = 40
s.frame_set(1)
if compact:
    compact_layout()
cam = s.camera
focus = cam.data.dof.focus_object


def setval(n, k, v):
    p = n.inputs[k]
    for l in list(p.links):
        n.id_data.links.remove(l)
    p.default_value = v


for mat in bpy.data.materials:
    if not mat.node_tree:
        continue
    for n in list(mat.node_tree.nodes):
        if n.type != "BSDF_PRINCIPLED":
            continue
        if "complete pins" in mat.name:
            setval(n, "Base Color", (0.26, 0.294, 0.34, 1))
            setval(n, "Transmission Weight", 0.13)
            setval(n, "Roughness", 0.245)
            setval(n, "Coat Weight", 0.25)
        if "tactile face" in mat.name:
            setval(n, "Specular IOR Level", 0.24)
            setval(n, "Base Color", (0.014, 0.019, 0.027, 1))
        if "ivory" in mat.name:
            setval(n, "Roughness", 0.34)
            setval(n, "Coat Weight", 0.09)
for o in s.objects:
    if o.name.startswith("Module_"):
        o.rotation_euler.z += random.uniform(-0.004, 0.004)
        o.location.z += random.uniform(-0.000035, 0.000035)
    if "_Dot_" in o.name:
        o.animation_data_clear()
        up = raised(o)
        o.data = o.data.copy()
        top = max(v.co.z for v in o.data.vertices)
        for v in o.data.vertices:
            v.co.z = top + (v.co.z - top) * 0.62
        o.location += o.parent.matrix_world.inverted().to_3x3() @ Vector(
            (0, 0, 0.000105 + random.uniform(-0.000015, 0.000015) + 0.00045 * up)
        )


def light(name, loc, w, size, h, col):
    l = bpy.data.objects[name]
    l.location = loc
    l.rotation_euler = (
        (Vector((0, 0, 0.054)) - l.location).to_track_quat("-Z", "Y").to_euler()
    )
    l.data.shape = "RECTANGLE"
    l.data.size = size
    l.data.size_y = h
    l.data.energy = w
    l.data.color = col


for name, a, e, r, y, ap, loc, w, sz, fill, ev in [
    ("A", 8, 73, 0.119, -0.002, 40, (-0.28, 0.2, 0.43), 2.25, 0.34, 0.26, 0.32),
    ("B", 31, 48, 0.082, -0.002, 22, (-0.31, 0.11, 0.29), 1.9, 0.19, 0.18, 0.23),
    ("C", -24, 29, 0.063, -0.002, 18, (0.30, 0.124, 0.225), 1.65, 0.16, 0.12, 0.05),
]:
    if args.view and args.view != name:
        continue
    focus.location = (0, y, 0.0547)
    a, e = radians(a), radians(e)
    cam.location = (
        focus.location + Vector((sin(a) * cos(e), -cos(a) * cos(e), sin(e))) * r
    )
    cam.rotation_euler = (
        (focus.location - cam.location).to_track_quat("-Z", "Y").to_euler()
    )
    cam.data.dof.aperture_fstop = ap
    light("Directional window", loc, w, sz, sz * 0.62, (1, 0.969, 0.918))
    light(
        "Soft reflection window", (0.04, -0.17, 0.22), fill, 0.17, 0.12, (0.82, 0.9, 1)
    )
    light(
        "Weak cool room bounce",
        (-0.15, 0.01, 0.09),
        0.047,
        0.11,
        0.035,
        (0.65, 0.79, 1),
    )
    s.view_settings.exposure = ev
    s.render.filepath = str(out / (name + "_macro.png"))
    if args.save_blend:
        bpy.ops.file.pack_all()
        bpy.ops.wm.save_as_mainfile(
            filepath=str(out / f"{name}_{args.layout}.blend"), copy=True
        )
    bpy.ops.render.render(write_still=True)
