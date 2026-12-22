"""Export the detector candidates used by the edge benchmark to ONNX.

Weights are downloaded by Ultralytics into the local cache and are not stored
in this repository. YOLO-World and YOLOE prompts are frozen at export time so
the produced ONNX files can run completely offline on the device.
"""

from __future__ import annotations

import argparse
from pathlib import Path

from ultralytics import YOLO, YOLOE, YOLOWorld


CLASSES = [
    "key",
    "cup",
    "bottle",
    "cell phone",
    "mouse",
    "chair",
    "apple",
    "banana",
    "orange",
    "button",
    "power button",
    "rotary knob",
    "switch",
    "washing machine panel",
    "dryer icon",
]


def move_export(exported: str, output: Path, name: str) -> Path:
    target = output / name
    Path(exported).replace(target)
    return target


def export_yolov8(output: Path) -> Path:
    model = YOLO("yolov8s.pt")
    exported = model.export(
        format="onnx", imgsz=(480, 640), opset=17, simplify=True, dynamic=False
    )
    return move_export(exported, output, "yolov8s-coco-480x640.onnx")


def export_yoloworld(output: Path) -> Path:
    model = YOLOWorld("yolov8s-worldv2.pt")
    model.set_classes(CLASSES)
    exported = model.export(
        format="onnx", imgsz=(480, 640), opset=17, simplify=True, dynamic=False
    )
    return move_export(exported, output, "yolov8s-worldv2-480x640.onnx")


def export_yoloe(output: Path) -> Path:
    model = YOLOE("yoloe-v8s-seg.pt")
    model.set_classes(CLASSES, model.get_text_pe(CLASSES))
    exported = model.export(
        format="onnx", imgsz=(480, 640), opset=17, simplify=True, dynamic=False
    )
    return move_export(exported, output, "yoloe-v8s-seg-480x640.onnx")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument(
        "--model", choices=("yolov8", "yoloworld", "yoloe", "all"), default="all"
    )
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    exporters = {
        "yolov8": export_yolov8,
        "yoloworld": export_yoloworld,
        "yoloe": export_yoloe,
    }
    selected = exporters if args.model == "all" else {args.model: exporters[args.model]}
    for name, exporter in selected.items():
        print(f"{name}: {exporter(args.output)}")


if __name__ == "__main__":
    main()
