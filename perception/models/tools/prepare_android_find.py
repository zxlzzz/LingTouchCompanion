"""Stage Android detector assets from three pre-exported FP32 ONNX files."""
from argparse import ArgumentParser
from pathlib import Path
from shutil import copyfile

ROOT = Path(__file__).resolve().parents[3]
LABELS = ROOT / "apps/harmony/entry/src/main/resources/rawfile/models"
MODELS = [
    ("coco", "coco", (1, 3, 480, 640), (1, 84, 6300)),
    ("world-s", "world-s", (1, 3, 640, 640), (1, 18, 8400)),
    ("world-m", "world-m", (1, 3, 640, 640), (1, 18, 8400)),
]


def main():
    import onnx

    parser = ArgumentParser(description=__doc__)
    for model, _, _, _ in MODELS:
        parser.add_argument("--" + model, type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    manifest = []
    for model, vocabulary, input_shape, output_shape in MODELS:
        path = getattr(options, model.replace("-", "_"))
        graph = onnx.shape_inference.infer_shapes(onnx.load(path)).graph
        for values, expected in ((graph.input, input_shape), (graph.output, output_shape)):
            if len(values) != 1 or values[0].type.tensor_type.elem_type != onnx.TensorProto.FLOAT:
                raise ValueError(f"{model}: expected one FP32 tensor")
            actual = tuple(dim.dim_value for dim in values[0].type.tensor_type.shape.dim)
            if actual != expected:
                raise ValueError(f"{model}: expected {expected}, got {actual}")
        label_file = vocabulary + ".labels.tsv"
        manifest.append((model, path, label_file, input_shape))
    options.output.mkdir(parents=True, exist_ok=True)
    rows = []
    for model, path, label_file, shape in manifest:
        filename = model + ".onnx"
        copyfile(path, options.output / filename)
        copyfile(LABELS / label_file, options.output / label_file)
        rows.append(f"{model} {filename} NCHW {shape[3]} {shape[2]} {label_file}\n")
    (options.output / "find_models.tsv").write_text("".join(rows), encoding="utf-8")


if __name__ == "__main__":
    main()
