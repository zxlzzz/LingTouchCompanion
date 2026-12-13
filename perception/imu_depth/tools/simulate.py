"""Render explicitly simulated CS30-shaped depth and BLE inputs, then run C++."""

import argparse
import json
import math
from pathlib import Path
import struct
import subprocess
import time

import numpy as np
from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT = 640, 480
FX = FY = 450.0
CX, CY = (WIDTH - 1) / 2, (HEIGHT - 1) / 2
TIME_NS = 1_000_000_000


def imu_rotation(roll, pitch, yaw):
    roll, pitch, yaw = np.deg2rad([roll, pitch, yaw])
    rx = np.array([[1, 0, 0], [0, np.cos(roll), -np.sin(roll)], [0, np.sin(roll), np.cos(roll)]])
    ry = np.array([[np.cos(pitch), 0, np.sin(pitch)], [0, 1, 0], [-np.sin(pitch), 0, np.cos(pitch)]])
    rz = np.array([[np.cos(yaw), -np.sin(yaw), 0], [np.sin(yaw), np.cos(yaw), 0], [0, 0, 1]])
    return rz @ ry @ rx


def render_depth(boxes, angles, camera_height):
    # Independent ray/box renderer. The t parameter is camera optical Z.
    world_from_imu = imu_rotation(*angles)
    local_from_world = np.array([[0, -1, 0], [1, 0, 0], [0, 0, 1]])
    imu_from_camera = np.array([[0, 0, 1], [-1, 0, 0], [0, -1, 0]])
    local_from_camera = local_from_world @ world_from_imu @ imu_from_camera
    ys, xs = np.mgrid[:HEIGHT, :WIDTH]
    rays = np.stack([(xs - CX) / FX, (ys - CY) / FY, np.ones_like(xs)], axis=-1)
    directions = rays @ local_from_camera.T
    origin = np.array([0, 0, camera_height])
    distances = np.full((HEIGHT, WIDTH), np.inf)
    for lower, upper in boxes:
        entry = np.zeros_like(distances)
        exit_distance = np.full_like(distances, np.inf)
        for axis in range(3):
            direction = directions[..., axis]
            parallel = np.abs(direction) < 1e-10
            safe_direction = np.where(parallel, 1, direction)
            first = (lower[axis] - origin[axis]) / safe_direction
            last = (upper[axis] - origin[axis]) / safe_direction
            near = np.minimum(first, last)
            far = np.maximum(first, last)
            near = np.where(parallel, -np.inf, near)
            far = np.where(parallel, np.inf, far)
            if origin[axis] < lower[axis] or origin[axis] > upper[axis]:
                far = np.where(parallel, -np.inf, far)
            entry = np.maximum(entry, near)
            exit_distance = np.minimum(exit_distance, far)
        hit = (entry <= exit_distance) & (entry > 0)
        distances = np.minimum(distances, np.where(hit, entry, np.inf))
    valid = np.isfinite(distances) & (distances >= 0.1) & (distances <= 5.0)
    depth = np.zeros((HEIGHT, WIDTH), dtype="<u2")
    depth[valid] = np.rint(distances[valid] * 1000).astype(np.uint16)
    return depth


def notification(angles):
    rotation = imu_rotation(*angles)
    acceleration_g = rotation.T @ np.array([0, 0, 1.0])
    values = [*acceleration_g, 0.0, 0.0, 0.0, *angles]
    scales = [16.0] * 3 + [2000.0] * 3 + [180.0] * 3
    raw = [int(np.clip(round(value / scale * 32768), -32768, 32767)) for value, scale in zip(values, scales)]
    return b"\x55\x61" + struct.pack("<9h", *raw)


def atomic_text(path, text):
    temporary = path.with_suffix(path.suffix + ".tmp")
    temporary.write_text(text, encoding="utf-8")
    temporary.replace(path)


def font(size):
    for filename in ["C:/Windows/Fonts/simsun.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"]:
        if Path(filename).is_file():
            return ImageFont.truetype(filename, size)
    return ImageFont.load_default()


def preview(depth, result, label, output):
    canvas = Image.new("RGB", (1280, 430), "white")
    draw = ImageDraw.Draw(canvas)
    draw.text((20, 12), "SIMULATION  " + label, fill="black", font=font(22))
    gray = np.zeros_like(depth, dtype=np.uint8)
    valid = depth > 0
    gray[valid] = np.clip(255 * (5.0 - depth[valid] / 1000) / 4.9, 15, 255).astype(np.uint8)
    canvas.paste(Image.fromarray(gray).resize((427, 320)), (20, 65))
    draw.text((20, 395), "Depth 640x480 / uint16 mm", fill="black", font=font(17))

    fine = np.asarray(result["fine_obstacles"], dtype=np.uint8)
    fine_image = Image.fromarray(np.where(fine, 0, 255).astype(np.uint8)).resize((360, 240), Image.Resampling.NEAREST)
    canvas.paste(fine_image, (490, 102))
    for x in range(0, 361, 40):
        draw.line((490 + x, 102, 490 + x, 342), fill="black")
    for y in range(0, 241, 40):
        draw.line((490, 102 + y, 850, 102 + y), fill="black")
    draw.text((490, 65), "10 cm observed obstacle cells", fill="black", font=font(17))
    draw.text((490, 365), "Black = supported obstacle cell", fill="black", font=font(17))

    bits = np.asarray(result["matrix"])
    for row in range(6):
        for col in range(9):
            x, y = 915 + col * 37, 112 + row * 45
            draw.ellipse((x, y, x + 23, y + 23), fill="black" if bits[row, col] else "white", outline="black", width=2)
    draw.text((905, 65), f"9x6 / K={result['k']} / far -> near", fill="black", font=font(17))
    draw.text((905, 398), f"lit={int(bits.sum())}, height={result['camera_height_m']:.2f}m", fill="black", font=font(17))
    canvas.save(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--out", type=Path, default=ROOT.parents[1] / ".build/imu-depth/simulation")
    parser.add_argument("--height", type=float, default=1.7)
    parser.add_argument("--k", type=int, choices=range(1, 17), default=3)
    args = parser.parse_args()
    binary = args.binary.resolve(strict=True)
    if not math.isfinite(args.height) or args.height <= 0 or args.height > 10:
        parser.error("height must be in (0, 10] metres")
    output = args.out.resolve()
    output.mkdir(parents=True, exist_ok=True)
    background = ((-8, 4.6, -4), (8, 4.7, 8))
    floor = ((-8, 0.1, -0.03), (8, 6, 0))
    objects = [((-0.75, 2.05, 0.35), (-0.15, 2.30, 1.4)),
               ((0.30, 2.65, 1.85), (0.95, 2.85, 2.2)),
               ((0.95, 1.65, 0.15), (1.10, 1.80, 2.4))]
    cases = [
        ("01_level_no_floor", "平视，无地面", (0, 0, 0), [background, *objects]),
        ("02_look_up_no_floor", "抬头25度，无地面", (0, -25, 0), [background, *objects]),
        ("03_look_down_floor", "低头25度，地面与障碍", (0, 25, 0), [background, floor, *objects]),
        ("04_roll_25", "侧倾25度", (25, 0, 0), [background, *objects]),
        ("05_thin_post_noise", "细柱与孤立噪点", (0, 0, 0), [background, ((0.03, 2.25, 0.2), (0.08, 2.30, 2.4))]),
        ("06_reflection_suspect", "反光可疑团与真实障碍", (0, 0, 0), [background, objects[0]]),
        ("07_floor_only", "仅地面与远背景", (0, 25, 0), [background, floor]),
    ]
    records = []
    rng = np.random.default_rng(20261129)
    for name, label, angles, boxes in cases:
        folder = output / name
        folder.mkdir(exist_ok=True)
        depth = render_depth(boxes, angles, args.height)
        if name == "05_thin_post_noise":
            ys = rng.integers(30, HEIGHT - 30, 80)
            xs = rng.integers(30, WIDTH - 30, 80)
            depth[ys, xs] = rng.integers(600, 1400, 80, dtype=np.uint16)
        if name == "06_reflection_suspect":
            depth[300:410, 430:560] = 0
            depth[340:365, 480:510] = 1200
        depth.tofile(folder / "depth.raw")
        (folder / "camera.conf").write_text(
            f"width = {WIDTH}\nheight = {HEIGHT}\nfx = {FX}\nfy = {FY}\ncx = {CX}\ncy = {CY}\n", encoding="utf-8")
        hex_packet = notification(angles).hex()
        (folder / "imu.txt").write_text(
            f"{TIME_NS - 10_000_000} {hex_packet}\n{TIME_NS + 10_000_000} {hex_packet}\n", encoding="utf-8")
        command = [str(binary), "--depth", str(folder / "depth.raw"), "--camera", str(folder / "camera.conf"),
                   "--imu", str(folder / "imu.txt"), "--settings", str(ROOT / "config/simulation.conf"),
                   "--time-ns", str(TIME_NS), "--k", str(args.k), "--height", str(args.height)]
        started = time.perf_counter()
        completed = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", timeout=30)
        elapsed = (time.perf_counter() - started) * 1000
        if completed.returncode:
            raise RuntimeError(f"{name}: {completed.stderr}\n{completed.stdout}")
        result = json.loads(completed.stdout)
        counts = np.asarray(result["obstacle_subblocks"])
        matrix = np.asarray(result["matrix"])
        assert result["ready"] and matrix.shape == (6, 9)
        assert np.array_equal(matrix, (counts >= args.k).astype(int))
        result["simulation"] = True
        result["assumed_imu_axes_in_camera"] = "+z,-x,-y"
        result["synthetic_imu_euler_deg"] = list(angles)
        result["spatial_height_interval_m"] = [0.15, 2.4]
        result["cli_wall_time_ms"] = round(elapsed, 2)
        result["timing_includes_process_start_io_and_calibration"] = True
        atomic_text(folder / "result.json", json.dumps(result, ensure_ascii=False, indent=2))
        preview(depth, result, label, folder / "preview.png")
        records.append({"name": name, "label": label, "preview": f"{name}/preview.png", "result": result})
        print(f"{name}: lit={matrix.sum()}, suspect={result['reflection_suspect_pixels']}, cli_ms={elapsed:.1f}")

    by_name = {record["name"]: record["result"] for record in records}
    assert np.sum(by_name["01_level_no_floor"]["matrix"]) > 0
    assert np.sum(by_name["02_look_up_no_floor"]["matrix"]) > 0
    assert np.sum(by_name["07_floor_only"]["matrix"]) == 0
    assert by_name["06_reflection_suspect"]["reflection_suspect_pixels"] > 0
    assert np.max(by_name["05_thin_post_noise"]["obstacle_subblocks"]) == 1
    template = (ROOT / "tools/viewer.html").read_text(encoding="utf-8")
    data = json.dumps(records, ensure_ascii=False).replace("<", "\\u003c")
    atomic_text(output / "index.html", template.replace("/*SCENES*/[]", data))
    atomic_text(output / "summary.json", json.dumps({"simulation": True, "cases": records}, ensure_ascii=False, indent=2))
    print("Viewer: " + str(output / "index.html"))


if __name__ == "__main__":
    main()
