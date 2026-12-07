# 家电面板文字与图标候选模型

本轮目标是完全离线地识别家电面板文字、数字显示和常见图标。候选必须能在 vivo S30 Pro mini 与 MatePad Pro 上通过 ONNX Runtime、Paddle Lite 或平台后端运行，最终由 `core/include/lingtouch/inference.h` 统一封装。

## 第一批候选

| 候选 | 任务 | 规模/特点 | 端侧路径 | 当前决定 |
|---|---|---|---|---|
| PP-OCRv6-tiny | 文字检测+识别 | 全系列约1.5M参数级；tiny 识别模型约4.4MB；针对屏幕、点阵和工业文字增强 | 官方 Android ONNX Runtime Demo；Harmony 侧复用 ONNX/C++ 后端 | 第一优先，先测速度 |
| PP-OCRv6-small | 文字检测+识别 | 全系列约7.7M参数级；small 识别模型约20.4MB；官方内部综合准确率高于 tiny | 与 tiny 使用同一 Android ONNX 流程 | 第二优先，与 tiny 做准确率/耗时权衡 |
| MobileCLIP2-S0 | 图标零样本分类/检索 | 通过图像和文本相似度判断“电源图标、烘干图标、模式图标”等，不必预先固定80类 | 需要导出图像编码器和固定文本向量；Android/Harmony 用 ONNX 或平台后端 | 图标首选研究候选 |
| PP-LCNet/YOLOv8n 自定义图标模型 | 固定图标分类/检测 | 需要自行收集并标注家电图标；训练后通常比零样本模型更小、更稳 | Paddle Lite/ONNX | 若 MobileCLIP2 误判多，作为第二阶段训练方案 |

## 为什么不继续用一个 VLM 包办

- MiniCPM-V 4.6 已在 vivo CPU 的 CLIP/mtmd 预热阶段异常退出，未形成有效推理结果。
- 面板文字更适合专用 OCR；小图标更适合零样本图文匹配或小型专用分类器。
- 分开后可分别测耗时、内存和准确率，也更容易在端侧替换。

## 测试顺序

1. 在 vivo 上跑 PP-OCRv6-tiny：清晰中文、反光、倾斜、小字、数码显示各至少3张。
2. 同图跑 PP-OCRv6-small；比较逐字准确率、整行准确率、P50/P95和峰值PSS。
3. 裁取面板图标，测试 MobileCLIP2-S0 对 `power, start, pause, dry, mode, temperature, timer, child lock` 等提示词的 Top-1/Top-3。
4. 加入“无目标/相似图形”负样本。最高相似度不够时必须返回未知，不能强行选择一个图标。
5. 在 MatePad Pro 上使用完全相同原图复测。

## 通过判据

- OCR：清晰印刷中文和数字显示应稳定正确；看不清时允许低置信度或空结果，不得猜字。
- 图标：Top-1 含义正确；无匹配图标时返回未知。相似的电源/启动、烘干/风扇、模式/设置必须单独记录混淆。
- 端侧：记录模型加载时间、单次推理平均值、P50、P95、空载/加载/峰值PSS。
- 所有结果附原图和带框文字/Top-k图标结果截图。

## 许可证提醒

- PaddleOCR 代码与模型按其官方开源许可使用，适合本项目继续验证。
- MobileCLIP2 代码为 MIT，但官方模型权重受 Apple Research Model 条款约束；当前比赛/学术测试可作为研究候选，未来产品化前必须重新核对授权，不能默认可商用。
