"""Offline YOLO -> YOLO-World routed object search.

This is a desktop/Android-validation harness, not the final Harmony UI. It
loads the same fixed-shape ONNX models used by the edge benchmark and emits a
single JSON result that the platform adapters can reproduce later.
"""

from __future__ import annotations

import argparse
import json
import time
from dataclasses import asdict, dataclass
from pathlib import Path

import cv2
import numpy as np
import onnxruntime as ort


COCO_NAMES = [
    "person", "bicycle", "car", "motorcycle", "airplane", "bus", "train", "truck", "boat",
    "traffic light", "fire hydrant", "stop sign", "parking meter", "bench", "bird", "cat", "dog",
    "horse", "sheep", "cow", "elephant", "bear", "zebra", "giraffe", "backpack", "umbrella",
    "handbag", "tie", "suitcase", "frisbee", "skis", "snowboard", "sports ball", "kite",
    "baseball bat", "baseball glove", "skateboard", "surfboard", "tennis racket", "bottle", "wine glass",
    "cup", "fork", "knife", "spoon", "bowl", "banana", "apple", "sandwich", "orange", "broccoli",
    "carrot", "hot dog", "pizza", "donut", "cake", "chair", "couch", "potted plant", "bed",
    "dining table", "toilet", "tv", "laptop", "mouse", "remote", "keyboard", "cell phone", "microwave",
    "oven", "toaster", "sink", "refrigerator", "book", "clock", "vase", "scissors", "teddy bear",
    "hair drier", "toothbrush",
]
COCO_ZH = [
    "人", "自行车", "汽车", "摩托车", "飞机", "公交车", "火车", "卡车", "船", "红绿灯", "消防栓",
    "停止标志", "停车计时器", "长椅", "鸟", "猫", "狗", "马", "羊", "牛", "大象", "熊", "斑马",
    "长颈鹿", "背包", "雨伞", "手提包", "领带", "行李箱", "飞盘", "滑雪板", "单板滑雪板", "球",
    "风筝", "棒球棒", "棒球手套", "滑板", "冲浪板", "网球拍", "瓶子", "酒杯", "杯子", "叉子",
    "刀", "勺子", "碗", "香蕉", "苹果", "三明治", "橙子", "西兰花", "胡萝卜", "热狗", "披萨",
    "甜甜圈", "蛋糕", "椅子", "沙发", "盆栽", "床", "餐桌", "马桶", "电视", "笔记本电脑",
    "鼠标", "遥控器", "键盘", "手机", "微波炉", "烤箱", "烤面包机", "水槽", "冰箱", "书", "时钟",
    "花瓶", "剪刀", "泰迪熊", "吹风机", "牙刷",
]
TUNED_THRESHOLDS = {
    "bottle": 0.32, "cup": 0.40, "banana": 0.30, "apple": 0.33,
    "orange": 0.35, "cell phone": 0.30, "mouse": 0.33, "chair": 0.31,
}
COCO_TARGETS: dict[str, tuple[int, str, float]] = {}
for _index, (_english, _chinese) in enumerate(zip(COCO_NAMES, COCO_ZH)):
    _entry = (_index, _english, TUNED_THRESHOLDS.get(_english, 0.25))
    COCO_TARGETS[_english] = _entry
    COCO_TARGETS[_chinese] = _entry
COCO_TARGETS.update({"水杯": COCO_TARGETS["cup"], "橘子": COCO_TARGETS["orange"]})

WORLD_CLASSES = [
    "key", "cup", "bottle", "cell phone", "mouse", "chair", "apple", "banana", "orange",
    "button", "power button", "rotary knob", "switch", "washing machine panel", "dryer icon",
]
WORLD_ALIASES = {
    "钥匙": "key", "key": "key", "按钮": "button", "button": "button",
    "电源按钮": "power button", "电源键": "power button", "power button": "power button",
    "旋钮": "rotary knob", "rotary knob": "rotary knob", "开关": "switch", "switch": "switch",
    "洗衣机面板": "washing machine panel", "washing machine panel": "washing machine panel",
    "烘干图标": "dryer icon", "dryer icon": "dryer icon",
}


@dataclass
class Detection:
    label: str
    score: float
    left: float
    top: float
    right: float
    bottom: float


def normalize_target(value: str) -> str:
    return " ".join(value.strip().lower().split())


def iou(a: Detection, b: Detection) -> float:
    width = max(0.0, min(a.right, b.right) - max(a.left, b.left))
    height = max(0.0, min(a.bottom, b.bottom) - max(a.top, b.top))
    intersection = width * height
    union = ((a.right - a.left) * (a.bottom - a.top) +
             (b.right - b.left) * (b.bottom - b.top) - intersection)
    return intersection / max(union, 1e-9)


def route(target: str, fixed_world: bool) -> tuple[str, int, str, float]:
    key = normalize_target(target)
    if key in COCO_TARGETS:
        class_id, label, threshold = COCO_TARGETS[key]
        return "yolo", class_id, label, threshold
    label = WORLD_ALIASES.get(key, key)
    if fixed_world and label not in WORLD_CLASSES:
        raise ValueError(
            f"固定词表 ONNX 不含 {target!r}；请改用 yolov8s-worldv2.pt 动态模式，或重新导出 ONNX"
        )
    # Conservative pre-test threshold. It must be calibrated with positive and
    # negative samples on each target before product use.
    class_id = WORLD_CLASSES.index(label) if fixed_world else 0
    return "yolo-world-fixed" if fixed_world else "yolo-world-dynamic", class_id, label, 0.50


class OnnxDetector:
    def __init__(self, model_path: Path) -> None:
        options = ort.SessionOptions()
        options.intra_op_num_threads = 4
        self.session = ort.InferenceSession(
            str(model_path), sess_options=options, providers=["CPUExecutionProvider"]
        )
        model_input = self.session.get_inputs()[0]
        if model_input.shape != [1, 3, 480, 640]:
            raise ValueError(f"unexpected input shape: {model_input.shape}")
        self.input_name = model_input.name

    def run(self, image_bgr: np.ndarray, class_id: int, label: str, threshold: float) -> list[Detection]:
        original_h, original_w = image_bgr.shape[:2]
        resized = cv2.resize(image_bgr, (640, 480), interpolation=cv2.INTER_LINEAR)
        tensor = resized[:, :, ::-1].transpose(2, 0, 1).astype(np.float32) / 255.0
        output = self.session.run(None, {self.input_name: tensor[None]})[0][0]
        if class_id + 4 >= output.shape[0]:
            raise ValueError(f"class {class_id} is outside model output {output.shape}")
        scores = output[class_id + 4]
        indexes = np.flatnonzero(scores >= threshold)
        candidates: list[Detection] = []
        sx, sy = original_w / 640.0, original_h / 480.0
        for index in indexes:
            cx, cy, width, height = output[:4, index]
            candidates.append(Detection(
                label=label, score=float(scores[index]),
                left=max(0.0, float(cx - width / 2) * sx),
                top=max(0.0, float(cy - height / 2) * sy),
                right=min(float(original_w - 1), float(cx + width / 2) * sx),
                bottom=min(float(original_h - 1), float(cy + height / 2) * sy),
            ))
        candidates.sort(key=lambda item: item.score, reverse=True)
        kept: list[Detection] = []
        for candidate in candidates:
            if all(iou(candidate, existing) <= 0.45 for existing in kept):
                kept.append(candidate)
            if len(kept) == 10:
                break
        return kept


class DynamicWorldDetector:
    def __init__(self, model_path: Path, label: str) -> None:
        from ultralytics import YOLOWorld

        self.model = YOLOWorld(str(model_path))
        self.model.set_classes([label])

    def run(self, image_bgr: np.ndarray, _class_id: int, label: str, threshold: float) -> list[Detection]:
        result = self.model.predict(image_bgr, imgsz=(480, 640), conf=threshold, iou=0.45, verbose=False)[0]
        detections: list[Detection] = []
        if result.boxes is None:
            return detections
        for box in result.boxes:
            left, top, right, bottom = (float(value) for value in box.xyxy[0].tolist())
            detections.append(Detection(label, float(box.conf[0]), left, top, right, bottom))
        return detections[:10]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--target", required=True)
    parser.add_argument("--yolo-model", type=Path, required=True)
    parser.add_argument("--world-model", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--repeats", type=int, default=1)
    args = parser.parse_args()

    fixed_world = args.world_model.suffix.lower() == ".onnx"
    backend, class_id, label, threshold = route(args.target, fixed_world=fixed_world)
    model_path = args.yolo_model if backend == "yolo" else args.world_model
    detector = (DynamicWorldDetector(model_path, label)
                if backend == "yolo-world-dynamic" else OnnxDetector(model_path))
    image_bytes = np.fromfile(args.image, dtype=np.uint8)
    image_bgr = cv2.imdecode(image_bytes, cv2.IMREAD_COLOR)
    if image_bgr is None:
        raise SystemExit(f"cannot read image: {args.image}")

    durations: list[float] = []
    detections: list[Detection] = []
    for _ in range(max(1, args.repeats)):
        started = time.perf_counter()
        detections = detector.run(image_bgr, class_id, label, threshold)
        durations.append((time.perf_counter() - started) * 1000.0)

    result = {
        "target": args.target, "backend": backend, "model": str(model_path),
        "label": label, "threshold": threshold, "found": bool(detections),
        "inference_ms": durations, "detections": [asdict(item) for item in detections],
    }
    print(json.dumps(result, ensure_ascii=False, indent=2))

    if args.output:
        canvas = image_bgr.copy()
        for item in detections:
            p0, p1 = (round(item.left), round(item.top)), (round(item.right), round(item.bottom))
            cv2.rectangle(canvas, p0, p1, (0, 255, 0), 2)
            cv2.putText(canvas, f"{item.label} {item.score:.2f}", p0,
                        cv2.FONT_HERSHEY_SIMPLEX, 0.6, (0, 255, 0), 2)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        suffix = args.output.suffix or ".png"
        encoded, image_data = cv2.imencode(suffix, canvas)
        if not encoded:
            raise SystemExit(f"cannot write output: {args.output}")
        image_data.tofile(args.output)


if __name__ == "__main__":
    main()
