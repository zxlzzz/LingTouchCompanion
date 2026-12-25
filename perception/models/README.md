# 灵触随行 · 端侧模型选型第一版

**推荐组合为 YOLOv8s COCO、YOLO-World M 和 PP-OCRv6 Tiny。** 空调遥控器保留 World S。选型阶段已完成，当前证据支持进入集成测试。远距离、小物体、无目标误报和持续运行开销仍需验证。

| 任务 | 选择与依据 | 试用边界 |
|---|---|---|
| 常见物品 | [YOLOv8s COCO](yolov8s-coco/README.md) 负责 80 类，鼠标和手机较容易找到 | 八类有调参参考，杯子与椅子不稳定 |
| 扩展寻物 | [World M](yolo-world-v2.1-m/README.md) 在两张眼镜图上优于 S 和 L，平板试测也能找到眼镜、台灯、显示器 | 近距离表现较好。两种钥匙、耳机、充电器、插座均有漏检 |
| 面板文字 | [PP-OCRv6 Tiny](ppocrv6-tiny/README.md) 按需读取文字与数字 | 温度和小字需复核，箭头等图标不在 OCR 范围 |

[MatePad Pro + CS30 试测及交接清单](harmony-trial/README.md)包含已测物品、失败案例和后续测量项。平板结果与下方安卓基准分开使用。运行 `python perception/models/tools/check_selection.py` 可从已存日志核对两份摘要、World 转换前后判定和词表顺序，无需照片或模型。

## 扩展寻物补测

- [YOLO-World S](yolo-world-v2.1-s/README.md) 与 M 均已导出固定 14 词 ONNX 并转换为 Lite MS。试验包保留 S 检测空调遥控器，其他九个扩展目标默认用 M。
- [YOLOE](yoloe-v8s-seg/README.md) 三个规格中，R3 词表仅 11s 的展开眼镜过线。
- [Grounding DINO Tiny](grounding-dino-tiny/README.md) 单目标查询在 30% 时有 7/10 无目标误报，暂不接入。

五张图均为 Linux 离线样本。30% 用于初筛，不能直接作为引导标准。World 和 YOLOE 使用 14 词，Grounding 使用单词组或三类联合查询，分数不可当作同口径准确率。原图、个人注册照和缓存张量不入库。手机基准与 MatePad 验收分开记录。

已有的 `segformer-b0-ade/` 是可选 RGB-D 地面先验，继续保留，不属于本轮寻物/OCR 候选对比。相机标定参数与预训练权重是两类资源：真实相机运行时读取本机标定，测试夹具中的标定不替代设备实测标定。

## 当前路线

1. 普通 YOLO 负责 COCO 已知的常见物品，作为寻物主检测器。
2. 固定版中书包、遥控器、笔记本电脑、键盘由 COCO 处理。World 的 14 个通道中使用其余 10 个。后续开放词汇版应在 COCO 漏掉指定目标时也串行调用 World 复查，即使该目标属于 80 类。两模型不逐帧并跑。
3. 开放词汇结果必须经过目标存在性验证；不能直接把最高置信度候选当成已找到。
4. 家电面板文字、按钮含义和图标另用 OCR/小型视觉语言模型，不要求检测模型猜文字。
5. [Harmony 试验入口](../../apps/harmony/README.md) 通过原生 Lite 后端实现 `core/include/lingtouch/inference.h`，支持单帧、连续找物及按需读面板。

## 候选模型阶段对比

| 模型 | 能力 | 优点 | 当前问题 | 阶段结论 |
|---|---|---|---|---|
| 普通 YOLOv8s（COCO） | 固定80类目标检测 | 三者中速度最快；无遮挡已知类别稳定性最好 | 只覆盖训练类别，遮挡瓶子/香蕉/鼠标仍会漏检 | 常见物品主模型 |
| YOLO-World M | 扩展寻物 | 两张眼镜图均检出 | 钥匙、插排漏检，端侧性能未知 | 已选定，已完成平板功能试测 |
| YOLO-World-V2.1-S | 开放词汇目标检测 | 能通过重新导出扩展词表；vivo CPU 已完成离线真机测试 | 遮挡漏检；负样本高分误报；当前 ONNX 词表在导出时固化 | 保留空调遥控器及对照测试 |
| YOLOE-v8s-seg | 开放词汇检测与分割 | 输出掩码，理论上更适合生成只凸起目标的点阵 | 真机误报和漏检未优于 YOLO-World；计算量与耗时更高 | 暂不选为兜底模型 |
| MiniCPM-V 4.6 | 小型视觉语言模型 | 可回答面板文字、图标和按钮含义 | vivo CPU 在 CLIP/mtmd 预热阶段异常退出 | 当前设备路线不通过，需换轻量 OCR/VLM |
| PP-OCRv6 tiny | 面板文字与数字 OCR | vivo 已完成纯离线真机运行，清晰按钮文字大多可读 | 液晶温度漏检；不理解上下箭头等图标；连续推理内存增长 | 选作文字读取模型，图标另选模型 |

## 早期安卓手机基准

| 模型 | 设备与后端 | 单图推理 | 内存 | 准确性结论 |
|---|---|---:|---:|---|
| YOLOv8s COCO | vivo S30 Pro mini；ONNX Runtime CPU 4线程 | 平均 P50 约 283 ms；P95均值约289 ms | 稳态 App 总 PSS 约 234 MiB | 正常8类表现最好；严重遮挡仍漏检；不覆盖钥匙和精细按钮 |
| YOLO-World-V2.1-S | vivo S30 Pro mini；ONNX Runtime CPU 4线程 | 平均约 317 ms；各图 P50 310–342 ms，P95 313–367 ms | 稳态 App 总 PSS 约 211 MiB；加载瞬时约 348 MiB | 正常目标可检出，但负样本和遮挡未通过 |
| YOLOE-v8s-seg | vivo S30 Pro mini；ONNX Runtime CPU 4线程 | P50 389–392 ms；P95 393–474 ms | 稳态 App 总 PSS 约 234 MiB | 遮挡 scene-18 漏瓶子和香蕉；同图候选比 YOLO-World更多，不通过 |
| MiniCPM-V 4.6 | vivo S30 Pro mini；CPU | 未进入有效推理 | 异常退出前无法形成有效峰值 | 不通过 |
| PP-OCRv6 tiny | vivo S30 Pro mini；ONNX Runtime CPU | 两张单次总耗时 668 ms、627 ms | 加载后约 180 MiB；推理后约 353 MiB、587 MiB | 第二张 14 个按钮文字中 13 个正确；`27℃` 漏检，箭头图标无法理解 |

### OCR 当前可用范围

- PP-OCRv6 tiny 已在 vivo S30 Pro mini 的独立离线程序中真实运行，不调用云端接口。
- 当前可读取大部分清晰的家电面板/遥控器印刷文字；第二张遥控器图片的 14 个按钮文字中有 13 个正确。
- 当前还不能理解温度调节的上、下箭头等图标；图标需要 MobileCLIP2 或专用图标模型。
- 液晶屏 `27℃` 存在漏检，`干燥辅热` 曾被错识别为 `蔬摆`，不能写成全部识别正确。
- 平板试验包也已反馈可读面板，尚无与安卓同图的逐字对照。
- 连续推理后 App 总 PSS 从约 353 MiB 增长到约 587 MiB，接入前需要排查图片或中间张量缓存。

手机指标仅适用于对应设备和测试协议。

## 普通 YOLO 已有 CS30 参数

| 类别 | 阈值 |
|---|---:|
| bottle | 0.32 |
| cup | 0.40 |
| banana | 0.30 |
| apple | 0.33 |
| orange | 0.35 |
| cell phone | 0.30 |
| mouse | 0.33 |
| chair | 0.31 |

这些阈值来自此前 CS30 实测，可作为普通 YOLO 基线；仍需用公共正负样本在两台设备上按统一协议复跑，才能与开放词汇模型形成严格横向准确率比较。

## 尚未完成

- 在 MatePad Pro 上对普通 YOLO、YOLO-World、YOLOE 使用完全相同图片复测。
- 补拍钥匙和家电面板正负样本；当前12张图片不能证明钥匙、按钮、文字和图标识别能力。
- 给图片补齐检测框级标注后计算 precision、recall、F1；目前只能报告逐场景通过/失败，不能伪造 mAP。

详细结果见各模型目录以及 [`edge_benchmark_protocol.md`](edge_benchmark_protocol.md)。

## 可复现入口

- `tools/export_detectors.py`：下载并导出普通 YOLOv8s、YOLO-World 或 YOLOE 的 640×480 ONNX。
- `tools/requirements.txt`：导出脚本的最小 Python 依赖。
- YOLO-World 当前把提示词固化在导出的 ONNX 中；要增加新名称需重新导出，不能把它描述成端侧任意文本实时编码。
- `tools/run_routed_detector.py` 已用真实模型做本机烟雾测试：完整 COCO 80 类均路由到 YOLO；scene-05 查询 `bottle` 以 0.867 分检出；`key` 路由到动态 YOLO-World，在无钥匙图片上返回 `found=false`。该结果只证明路由和推理链可运行，不替代手机/MatePad 性能数据。
- 动态 YOLO-World 使用 `.pt` 模型和 CLIP 文本编码器，可在运行时调用 `set_classes([用户输入])`。首次运行还需约 338 MB 的 CLIP 权重；MatePad 必须同时部署文本编码能力，单独放固定词表 ONNX 不能实现任意名称。
