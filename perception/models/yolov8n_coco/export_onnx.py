"""Export the original YOLOv8n checkpoint with a fixed input and no NMS."""

from local_network import prepare, load
prepare()

import argparse
from pathlib import Path

import onnx
import torch
from ultralytics.nn.modules import C2f


class DistributionExpectation(torch.nn.Module):
    """Compute the DFL expectation without a 1×1 convolution on anchor data."""

    def __init__(self, dfl):
        super().__init__()
        self.bins = dfl.c1
        self.register_buffer("weights", dfl.conv.weight.detach().reshape(1, 1, self.bins, 1))

    def forward(self, logits):
        batch, _, anchors = logits.shape
        probabilities = logits.reshape(batch, 4, self.bins, anchors).softmax(dim=2)
        return (probabilities * self.weights).sum(dim=2)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("weights", type=Path)
    parser.add_argument("onnx_file", type=Path)
    parser.add_argument("--size", nargs=2, type=int, metavar=("WIDTH", "HEIGHT"),
                        default=(416, 320))
    args = parser.parse_args()
    width, height = args.size

    torch.set_num_threads(4)
    model = load(args.weights).fuse(verbose=False)
    head = model.model[-1]
    head.dfl = DistributionExpectation(head.dfl)
    for block in model.modules():
        if isinstance(block, C2f):
            block.forward = block.forward_split
    head.export = True
    head.format = "onnx"
    image = torch.zeros((1, 3, height, width), dtype=torch.float32)
    with torch.inference_mode():
        model(image)
        torch.onnx.export(
            model, image, str(args.onnx_file), input_names=["images"],
            output_names=["output0"], opset_version=12, dynamo=False,
        )
    graph = onnx.load(args.onnx_file)
    # The 2.1.0 converter rejects an explicit MaxPool dilations attribute,
    # even when it is identical to the ONNX default.
    for node in graph.graph.node:
        if node.op_type == "MaxPool":
            for attribute in list(node.attribute):
                if attribute.name == "dilations" and all(value == 1 for value in attribute.ints):
                    node.attribute.remove(attribute)
    onnx.checker.check_model(graph)
    onnx.save(graph, args.onnx_file)
    print("ONNX operators:", ", ".join(sorted({node.op_type for node in graph.graph.node})))
    Path(__file__).with_name("labels.txt").write_text(
        "".join(f"{model.names[index]}\n" for index in range(len(model.names))),
        encoding="utf-8",
    )


if __name__ == "__main__":
    main()
