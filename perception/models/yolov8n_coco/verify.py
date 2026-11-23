"""Compare YOLOv8n weights with the Windows MindSpore Lite C runtime."""

from local_network import prepare, load
prepare()

import argparse
import ctypes as ct
import json
import os
from contextlib import ExitStack
from pathlib import Path
from time import perf_counter

import cv2
import numpy as np
import torch

class TensorArray(ct.Structure):
    _fields_ = [("size", ct.c_size_t), ("tensors", ct.POINTER(ct.c_void_p))]


class LiteModel:
    def __init__(self, runtime, model, threads, stack, support_dlls):
        lib = runtime / "runtime" / "lib"
        stack.enter_context(os.add_dll_directory(str(lib)))
        stack.enter_context(os.add_dll_directory(str(runtime / "runtime" / "third_party" / "glog")))
        if support_dlls:
            stack.enter_context(os.add_dll_directory(str(support_dlls.resolve())))
        dll = ct.CDLL(str(lib / "libmindspore-lite.dll"))

        def bind(name, result, *arguments):
            function = getattr(dll, name)
            function.restype = result
            function.argtypes = arguments
            return function

        ptr = ct.c_void_p
        context = bind("MSContextCreate", ptr)()
        bind("MSContextSetThreadNum", None, ptr, ct.c_int)(context, threads)
        device = bind("MSDeviceInfoCreate", ptr, ct.c_int)(0)  # CPU
        bind("MSContextAddDeviceInfo", None, ptr, ptr)(context, device)
        self.model = ptr(bind("MSModelCreate", ptr)())
        destroy = bind("MSModelDestroy", None, ct.POINTER(ptr))
        stack.callback(destroy, ct.byref(self.model))
        build = bind("MSModelBuildFromFile", ct.c_int, ptr, ct.c_char_p, ct.c_int, ptr)
        self.check(build(self.model, os.fsencode(model), 0, context), "MSModelBuildFromFile")
        self.inputs = bind("MSModelGetInputs", TensorArray, ptr)(self.model)
        if self.inputs.size != 1:
            raise ValueError(f"Expected one input, got {self.inputs.size}")
        self.predict = bind("MSModelPredict", ct.c_int, ptr, TensorArray,
                            ct.POINTER(TensorArray), ptr, ptr)
        self.shape = bind("MSTensorGetShape", ct.POINTER(ct.c_int64),
                          ptr, ct.POINTER(ct.c_size_t))
        self.name = bind("MSTensorGetName", ct.c_char_p, ptr)
        self.dtype = bind("MSTensorGetDataType", ct.c_int, ptr)
        self.format = bind("MSTensorGetFormat", ct.c_int, ptr)
        self.mutable_data = bind("MSTensorGetMutableData", ptr, ptr)
        self.data = bind("MSTensorGetData", ptr, ptr)
        self.input = self.tensor_info(self.inputs.tensors[0])

    @staticmethod
    def check(status, operation):
        if status != 0:
            raise RuntimeError(f"{operation} returned {status}")

    def tensor_info(self, tensor):
        rank = ct.c_size_t()
        shape = self.shape(tensor, ct.byref(rank))
        dtype = self.dtype(tensor)
        if dtype != 43:  # kMSDataTypeNumberTypeFloat32
            raise ValueError(f"Expected float32, got MindSpore data type {dtype}")
        return {"name": self.name(tensor).decode(), "shape": tuple(shape[:rank.value]),
                "dtype": "float32", "format_id": self.format(tensor)}

    def run(self, nchw, timed_runs=0):
        _, _, height, width = nchw.shape
        if self.input["shape"] == nchw.shape:
            tensor = nchw
        elif self.input["shape"] == (1, height, width, 3):
            tensor = np.ascontiguousarray(nchw.transpose(0, 2, 3, 1))
        else:
            raise ValueError(f"Unexpected input: {self.input}")
        ct.memmove(self.mutable_data(self.inputs.tensors[0]), tensor.ctypes.data, tensor.nbytes)
        outputs = TensorArray()
        elapsed = []
        warmup = 5 if timed_runs else 0
        for index in range(max(1, warmup + timed_runs)):
            start = perf_counter()
            self.check(self.predict(self.model, self.inputs, ct.byref(outputs), None, None),
                       "MSModelPredict")
            if index >= warmup and timed_runs:
                elapsed.append((perf_counter() - start) * 1000)
        if outputs.size != 1:
            raise ValueError(f"Expected one output, got {outputs.size}")
        output = outputs.tensors[0]
        info = self.tensor_info(output)
        output_shape = (1, 84, sum((height // stride) * (width // stride)
                                   for stride in (8, 16, 32)))
        if info["shape"] != output_shape:
            raise ValueError(f"Unexpected output: {info}")
        data = ct.cast(self.data(output), ct.POINTER(ct.c_float))
        array = np.ctypeslib.as_array(data, shape=(int(np.prod(output_shape)),))
        return array.reshape(output_shape).copy(), info, elapsed


def preprocess(image, target_width, target_height):
    height, width = image.shape[:2]
    scale = min(target_width / width, target_height / height)
    scaled_w, scaled_h = round(width * scale), round(height * scale)
    left, top = (target_width - scaled_w) // 2, (target_height - scaled_h) // 2
    resized = cv2.resize(image, (scaled_w, scaled_h), interpolation=cv2.INTER_LINEAR)
    padded = np.full((target_height, target_width, 3), 114, np.uint8)
    padded[top:top + scaled_h, left:left + scaled_w] = resized
    rgb_chw = np.ascontiguousarray(padded[:, :, ::-1].transpose(2, 0, 1), dtype=np.float32)
    return rgb_chw[None] / np.float32(255), (scale, left, top, width, height)


def detections(prediction, geometry, names, threshold=.25):
    scale, left, top, width, height = geometry
    rows = prediction[0].T
    scores = rows[:, 4:].max(axis=1)
    classes = rows[:, 4:].argmax(axis=1)
    result = []
    for class_id in np.unique(classes[scores >= threshold]):
        indices = np.flatnonzero((classes == class_id) & (scores >= threshold))
        boxes = rows[indices, :4].copy()
        boxes[:, :2] -= boxes[:, 2:] / 2
        keep = cv2.dnn.NMSBoxes(boxes.tolist(), scores[indices].tolist(), threshold, 0.45)
        for local_index in np.asarray(keep, dtype=int).reshape(-1):
            x, y, w, h = boxes[local_index]
            xyxy = (np.array([x, y, x + w, y + h]) - [left, top, left, top]) / scale
            xyxy = np.clip(xyxy, 0, [width, height, width, height])
            result.append({"class": names[int(class_id)], "score": float(scores[indices[local_index]]),
                           "xyxy": xyxy.tolist()})
    return sorted(result, key=lambda detection: detection["score"], reverse=True)


def iou(a, b):
    a, b = np.asarray(a), np.asarray(b)
    overlap = np.maximum(0, np.minimum(a[2:], b[2:]) - np.maximum(a[:2], b[:2]))
    intersection = overlap.prod()
    return float(intersection / ((a[2:] - a[:2]).prod() + (b[2:] - b[:2]).prod() - intersection))


def annotate(image, original, lite, path):
    panels = []
    for title, detection, color in (("PyTorch", original, (255, 160, 0)),
                                    ("MindSpore Lite", lite, (0, 220, 0))):
        panel = image.copy()
        x1, y1, x2, y2 = map(round, detection["xyxy"])
        cv2.rectangle(panel, (x1, y1), (x2, y2), color, 2)
        text = f'{title}  cup {detection["score"]:.4f}'
        cv2.rectangle(panel, (0, 0), (330, 30), (0, 0, 0), -1)
        cv2.putText(panel, text, (8, 21), cv2.FONT_HERSHEY_SIMPLEX, 0.58, color, 1, cv2.LINE_AA)
        panels.append(panel)
    if not cv2.imwrite(str(path), np.hstack(panels)):
        raise OSError(f"Could not save {path}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("weights", type=Path)
    parser.add_argument("runtime", type=Path)
    parser.add_argument("model", type=Path)
    parser.add_argument("cup_photo", type=Path)
    parser.add_argument("capture_dir", type=Path)
    parser.add_argument("--size", nargs=2, type=int, metavar=("WIDTH", "HEIGHT"),
                        default=(416, 320))
    parser.add_argument("--score", type=float, default=.15)
    parser.add_argument("--annotated", type=Path)
    parser.add_argument("--support-dlls", type=Path)
    args = parser.parse_args()

    torch.set_num_threads(4)
    original = load(args.weights)
    paths = [args.cup_photo, *sorted(args.capture_dir.glob("*.jpg"))]
    with ExitStack() as stack, torch.inference_mode():
        lite = LiteModel(args.runtime.resolve(), args.model.resolve(), 4, stack, args.support_dlls)
        for index, path in enumerate(paths):
            image = cv2.imread(str(path), cv2.IMREAD_COLOR)
            if image is None:
                raise ValueError(f"Could not decode {path}")
            nchw, geometry = preprocess(image, *args.size)
            reference = original(torch.from_numpy(nchw))[0].numpy()
            converted, output, elapsed = lite.run(nchw, timed_runs=30 if index == 0 else 0)
            reference_boxes = detections(reference, geometry, original.names, args.score)
            lite_boxes = detections(converted, geometry, original.names, args.score)
            assert len(reference_boxes)==len(lite_boxes),(path,reference_boxes,lite_boxes)
            matched=[]
            for box in reference_boxes:
                candidates=[b for b in lite_boxes if b['class']==box['class']]
                assert candidates,(path,box)
                other=max(candidates,key=lambda b:iou(box['xyxy'],b['xyxy']))
                overlap=iou(box['xyxy'],other['xyxy']);score_delta=abs(box['score']-other['score'])
                assert overlap>.999 and score_delta<.001,(path,box,other)
                matched.append(dict(category=box['class'],iou=overlap,score_delta=score_delta))
            target_scores={name:dict(pytorch=float(reference[0,4+category].max()),lite=float(converted[0,4+category].max())) for category,name in [(39,'bottle'),(41,'cup'),(46,'banana')]}
            for score in target_scores.values():assert abs(score['pytorch']-score['lite'])<.001
            print(json.dumps({"matched":matched,"target_scores":target_scores,"file": path.name, "source_shape": image.shape,
                              "pytorch": reference_boxes, "lite": lite_boxes,
                              "max_raw_abs_delta": float(np.max(np.abs(reference - converted)))}))
            if index == 0:
                print(json.dumps({"input": lite.input, "output": output, "threads": 4,
                                  "warmup": 5, "runs": len(elapsed), "mean_ms": np.mean(elapsed),
                                  "median_ms": np.median(elapsed), "min_ms": min(elapsed),
                                  "max_ms": max(elapsed)}))
                cup_pt = next((box for box in reference_boxes if box["class"] == "cup"), None)
                cup_ms = next((box for box in lite_boxes if box["class"] == "cup"), None)
                if cup_pt is None or cup_ms is None:
                    raise RuntimeError("Both models must detect a cup above 0.25")
                overlap = iou(cup_pt["xyxy"], cup_ms["xyxy"])
                score_delta = abs(cup_pt["score"] - cup_ms["score"])
                print(json.dumps({"cup_iou": overlap, "cup_abs_score_delta": score_delta}))
                if overlap < 0.95 or score_delta > 0.01:
                    raise RuntimeError("Cup boxes or scores diverged")
                if args.annotated:
                    annotate(image, cup_pt, cup_ms, args.annotated)


if __name__ == "__main__":
    main()
