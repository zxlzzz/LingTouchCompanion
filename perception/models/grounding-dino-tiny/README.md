# Grounding DINO Tiny 文字寻物评测

## 单目标查询

| 指标 | 黑柄钥匙 | 银色钥匙 | 展开眼镜 | 折叠眼镜 | 插排 |
|---|---:|---:|---:|---:|---:|
| 目标峰值 % | 38.26 | 37.33 | 88.64 | 88.71 | 71.49 |

输入为 ImageNet 均值和标准差归一化 RGB FP32 [1,3,H,W]，另有 BERT token ID、注意力掩码等 [1,L]。默认竖图 H×W 为 1066×800，横图为 800×1066。配置对应 logits [1,900,256]、归一化中心宽高框 [1,900,4]。Linux CPU 三线程单目标前向中位 13.45 秒，进程峰值 RSS 约 2.41 GiB（含加载）。误报风险高，暂不用于方向或点阵引导。

未测杯子及面板文字，文字由 OCR 负责。Android 和 MatePad 均无单次耗时、内存或截图。无 ONNX 或 MS 转换尝试；共享权重问题发生在 PyTorch 加载阶段。原始坐标和耗时见 [offline.log](offline.log)。

来源 https://huggingface.co/IDEA-Research/grounding-dino-tiny 。下载 model.safetensors（689359096 字节）和 vocab.txt，校验 SHA256SUMS。仅在 Linux CPU 测试原始 FP32 权重，未导出 ONNX 或 MS。手机、MatePad、新 CS30 性能、截图和面板 OCR 均无本轮数据。照片不入库，不使用注册照或图像提示。

Python 3.12，Torch 2.6 CPU，Transformers 4.49.0，tokenizers 0.21.1，Pillow、safetensors、NumPy。首次严格加载时共享框回归头缺少重复键（shared-head.log），按模型中相同参数地址恢复别名，再严格校验。
```
OMP_NUM_THREADS=3 HF_HUB_OFFLINE=1 python -u bench.py model.safetensors YOLOworld测试.zip >offline.log
python report.py
```

按原 ZIP 文件名升序对应黑柄钥匙、银色钥匙、展开眼镜、折叠眼镜、插排。640 组长边 640，native 和 single 短边 800、长边上限 1333。前两组联合查询 key. glasses. power strip.，single 每次只问一个。按短语内词元和候选框的最大 sigmoid 分数统计，保留归一化 xyxy、前向毫秒、进程历史峰值 RSS（KiB，含加载）。联合组每次前向有三行。30% 仅为探索性筛选线，不能跨模型解释为准确率。负例来自同批其余两类查询，需另采真实无目标帧。

### 结果
25 次前向，45 个目标查询。single 依次为 38.26%、37.33%、88.64%、88.71%、71.49%。首图包含钥匙串，次图银色钥匙，眼镜和插排均定位正确。按 30% 统计，10 个无目标查询有 7 个误报，绿色小瓶被判为钥匙 44.90%。按 50% 回看为 3/5 命中及 0/10 误报，仅供探索。联合查询时两种尺寸均错框黑柄钥匙。暂不接入点阵引导。后续使用新版 CS30 正负例复测，优先评估无注册照的端侧模型。
