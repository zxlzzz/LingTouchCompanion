# 检测模型复现工具

在独立 Python 环境中安装依赖并导出模型：

```powershell
python -m pip install -r perception/models/tools/requirements.txt
python perception/models/tools/export_detectors.py --model yolov8 --output weights
python perception/models/tools/export_detectors.py --model yoloworld --output weights
```

`weights/` 和导出的 `.onnx` 是本地产物，不提交仓库。普通 YOLOv8s 使用 COCO 80 类；YOLO-World 使用脚本中的 15 个固定提示词。两者均导出为 640×480、FP32、opset 17 的 ONNX，和 README 中 vivo 实测配置一致。

YOLO-World 若需支持新的物品名称，需要修改 `CLASSES` 后重新导出。当前方案不是在手机端实时运行文本编码器。

本机离线路由验证：

```powershell
python perception/models/tools/run_routed_detector.py `
  --image test.png --target 杯子 `
  --yolo-model weights/yolov8s-coco-480x640.onnx `
  --world-model weights/yolov8s-worldv2-480x640.onnx `
  --output output/cup.png --repeats 5
```

完整 COCO 80 类会选择 `yolo`。`--world-model` 传入 `yolov8s-worldv2.pt` 时，其他任意名称会在运行时通过 `set_classes([用户输入])` 生成动态提示词，并选择 `yolo-world-dynamic`；传入 ONNX 时只能使用该 ONNX 导出时固化的词表，并显示为 `yolo-world-fixed`。输出 JSON 包含实际选择的后端、阈值、耗时、是否找到和检测框。未通过阈值时 `found=false`，不会强行选择画面中最高分候选。

开放词汇表示“可以输入训练类别之外的文本进行零样本检测”，不表示现实中的每一种物体都必然识别正确。动态 `.pt` 模式适合电脑验证；MatePad 若要保留任意文本能力，还需要同时部署文本编码器和检测器，不能只部署一个固定词表 ONNX。
