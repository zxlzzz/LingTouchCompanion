# 端侧模型对比

本目录用于任务 6 的离线真机候选模型测试。当前提交保存可复现方法、真机数据和测试图；模型权重不入库，暂不合并进 App。

已有的 `segformer-b0-ade/` 是可选 RGB-D 地面先验，继续保留，不属于本轮寻物/OCR 候选对比。相机标定参数与预训练权重是两类资源：真实相机运行时读取本机标定，测试夹具中的标定不替代设备实测标定。

## 当前路线

1. 普通 YOLO 负责 COCO 已知的常见物品，作为寻物主检测器。
2. YOLO-World 或后续开放词汇模型只处理普通 YOLO 不支持的名称；电脑动态模式接受任意文本提示，固定 ONNX 只接受导出词表。
3. 开放词汇结果必须经过目标存在性验证；不能直接把最高置信度候选当成已找到。
4. 家电面板文字、按钮含义和图标另用 OCR/小型视觉语言模型，不要求检测模型猜文字。
5. 后续接入统一实现 `core/include/lingtouch/inference.h`，本轮不改 App 接口。

## 候选模型阶段对比

| 模型 | 能力 | 优点 | 当前问题 | 阶段结论 |
|---|---|---|---|---|
| 普通 YOLOv8s（COCO） | 固定80类目标检测 | 三者中速度最快；无遮挡已知类别稳定性最好 | 只覆盖训练类别，遮挡瓶子/香蕉/鼠标仍会漏检 | 常见物品主模型 |
| YOLO-World-V2.1-S | 开放词汇目标检测 | 能通过重新导出扩展词表；vivo CPU 已完成离线真机测试 | 遮挡漏检；负样本高分误报；当前 ONNX 词表在导出时固化 | 兜底候选，不能单独交付 |
| YOLOE-v8s-seg | 开放词汇检测与分割 | 输出掩码，理论上更适合生成只凸起目标的点阵 | 真机误报和漏检未优于 YOLO-World；计算量与耗时更高 | 暂不选为兜底模型 |
| MiniCPM-V 4.6 | 小型视觉语言模型 | 可回答面板文字、图标和按钮含义 | vivo CPU 在 CLIP/mtmd 预热阶段异常退出 | 当前设备路线不通过，需换轻量 OCR/VLM |
| PP-OCRv6 tiny | 面板文字与数字 OCR | vivo 已完成纯离线真机运行，清晰按钮文字大多可读 | 液晶温度漏检；不理解上下箭头等图标；连续推理内存增长 | 文字候选保留，图标另选模型 |

## 已确认的真机数据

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
- 当前是独立安卓测试程序跑通，尚未接入正式 App；MatePad 数据待同图复测后补充。
- 连续推理后 App 总 PSS 从约 353 MiB 增长到约 587 MiB，接入前需要排查图片或中间张量缓存。

这里不填写未经同一协议复测的普通 YOLO 手机耗时，也不把桌面预检冒充真机数据。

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
