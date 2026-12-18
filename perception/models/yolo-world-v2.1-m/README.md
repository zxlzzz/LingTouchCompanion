# YOLO-World v2 M 固定词表

选作扩展寻物主模型。使用 [Ultralytics v8.3.0 资产](https://github.com/ultralytics/assets/releases/download/v8.3.0/yolov8m-worldv2.pt) 的 yolov8m-worldv2.pt，类别顺序见 world14m.json。更换类别需要重新导出。杯子由 COCO 处理，面板文字由 OCR 处理。

## 转换和核验

在本目录准备权重、Ultralytics、CLIP、ONNX、NumPy 和 Linux x64 MindSpore Lite 2.3.1。将 L 导出为 Lite 解压根目录，配置运行库路径。保留两版输出以便比对。

```bash
export LD_LIBRARY_PATH="$L/runtime/lib:$L/tools/converter/lib:${LD_LIBRARY_PATH:-}"
python export.py
python patch.py
bash ../yolo-world-v2.1-s/R3/convert.sh world14
mkdir -p half
cp world14.onnx half/
bash ../yolo-world-v2.1-s/R3/convert.sh half/world14 --fp16=on
sha256sum -c SHA256SUMS
```

原始 ONNX 导出成功。patch.py 用乘法和求和替换 DFL 卷积，用 Max 处理仅有下界的 Clip。两版 MS 均通过 Linux 加载与回放，见 convert.log、half.log、check.log。发布试验资源将 half/world14.ms 重命名为 world14m.ms（56,149,168 字节），使用半精度权重以满足试验接口的 64 MiB 限制。输入 RGB FP32 NCHW [1,3,640,640]，等比补边。输出 FP32 [1,18,8400]，前四通道为框，其余为类别分数。哈希仅对应本轮产物，导出环境变化可能改变文件。

## 五图回放与真机观察

check.log 中 RESULT 为样本编号及目标通道峰值百分数，依次对应 PT、原始 ONNX、修补 ONNX、FP32 MS、半精度权重 MS。maxdiff 为 PT 与半精度版本所有类别分数的最大绝对差（0–1）。

| 编号及场景 | PT (%) | 半精度权重 MS (%) |
|---|---:|---:|
| 0 黑柄钥匙 | 0.84 | 0.84 |
| 1 银色钥匙 | 0.23 | 0.23 |
| 2 展开眼镜 | 83.26 | 83.16 |
| 3 折叠眼镜 | 65.32 | 64.51 |
| 4 插排 | 0.08 | 0.08 |

五图在 30% 筛选线两侧的归属一致。两种钥匙和插排在原始 PT 上也偏低，仅降低阈值可能引入误报。原图不入库。

MatePad Pro + CS30 试用中眼镜、台灯和显示器可检出，钥匙放大复试仍漏检。详见[试测记录](../harmony-trial/README.md)。缺少同帧对照及截图。手机 M 版未测，MatePad 单次耗时和内存未采集。下一步按距离分组采集正负样本，评估误报与端侧开销。
