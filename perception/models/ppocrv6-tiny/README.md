# PP-OCRv6 tiny 端侧实测

## Harmony 面板试测

检测和识别已从 ONNX 转为 MindSpore Lite 试验资源。检测 det.ms 输入 [1,3,640,640]，输出概率图 [1,1,640,640]。识别 fixed.ms 输入 [1,3,48,320]，输出 [1,40,6906]。按配套 ctc.json 解码，字典和模型须一起校验。

MatePad Pro + CS30 已反馈面板可读，未逐字核对中英文、数字及温度，也未采集单次耗时、内存和该轮截图。后续重点回归手机出现过的「27℃」和「干燥辅热」错误。箭头、图标不做 OCR 语义推断。

## Android 基准

PP-OCRv6 tiny 已在 vivo S30 Pro mini 的独立安卓程序中离线跑通，可以读取大部分清晰的家电面板和遥控器印刷文字。它只负责文字检测与识别，不能把上、下箭头等非文字图标解释为“升温/降温”；图标理解需要另一个轻量模型。

## 模型与配置

| 项目 | 值 |
|---|---|
| 任务 | 家电面板文字、数字显示的检测与识别 |
| 模型 | PP-OCRv6 tiny 检测模型 + tiny 识别模型 |
| 模型文件 | 检测 ONNX 约 1.8 MB；识别 ONNX 约 4.5 MB |
| 端侧后端 | 官方 Android ONNX Runtime Demo |
| 网络接口 | 不使用；模型与图片均在设备本地运行 |

## vivo S30 Pro mini

- 已下载官方 PP-OCRv6 tiny 检测和识别 ONNX，并放入官方 Android Demo。
- 已使用工程指定的 Gradle 8.9 构建出 debug APK，包名为 `com.paddle.ocr.demo`，并在 vivo S30 Pro mini 本地安装运行。
- 官方 Demo 原先依赖 `com.quickbirdstudios:opencv:4.5.3`，在该手机上因缺少 `__sfp_handle_exceptions` 无法加载；改为修正版 `4.5.3.0` 后正常运行。
- APK 当前位于 `_upstream/PaddleOCR/deploy/ppocr-android/app/build/outputs/apk/debug/app-debug.apk`。
- 模型加载完成、尚未选图时，App 总 PSS 约 180 MiB。
- 第一张空调遥控器实测：检测 475 ms、识别 182 ms、总计 668 ms；推理完成后 App 总 PSS 约 353 MiB（`TOTAL PSS=361783 KiB`）。
- 遥控器按钮的 `开/关、模式、节能、风速、制冷、制热、上下扫风、左右扫风、静音、强劲、定时、灯光、干燥/辅热、睡眠` 均识别正确。
- 液晶屏 `27℃` 未稳定检出；背景纸张上的手写数字被大量检出，说明实际接入时需要先裁剪面板区域，并调整检测/识别阈值。
- 第二张使用纯背景下的同一遥控器：检测 532 ms、识别 89 ms、总计 627 ms；14 个按钮文字中 13 个正确。`干燥辅热` 被错识别为 `蔬摆`（34.31%），`27℃` 未检出，顶部品牌被识别为 `GGREE格P`；背景无明显误检。
- 第二张显示，识别置信度下限设为 0.5 可以拒绝 `蔬摆` 这项低置信度错字，但无法挽回未检出的 `27℃`。液晶区域仍需单独裁剪、对比度增强或专用段码识别。
- 温度调节的上、下箭头没有被理解。它们不是文字，PP-OCR 只能尝试检测字符，后续需用 MobileCLIP2 或专用图标分类/检测模型补足。
- 第二张推理完成后 App 总 PSS 增长到约 587 MiB（`TOTAL PSS=601255 KiB`）。连续两张图片从约 353 MiB 增长到约 587 MiB，表明官方 Demo 存在图片/中间张量缓存未及时释放或其他连续推理内存增长，接入前必须继续定位。
- 目前只有两张图的单次推理结果，不能据此宣称整体准确率，也还没有 P50/P95。
- MatePad Pro 仍需以相同原图和模型复测。

## 第一张证据

- `evidence/vivo-remote-result.png`：空调遥控器原图、文字框、单项置信度与耗时的完整应用截图。
- `evidence/vivo-result-02.png`：纯背景遥控器第二次推理结果。
- `evidence/vivo-result-02-list.png`：第二张完整文字列表与置信度，其中第 14 项为错误结果 `蔬摆`（34.31%）。
- `evidence/vivo-fixed2.png`：修复 OpenCV 依赖后模型正常加载的主界面。
- `evidence/vivo-error-detail.png`：修复前 `4.5.3` 缺少系统符号的原始错误证据。

## 测试图片要求

每种面板至少保留清晰正视、倾斜、反光、弱光、小字/数码管、图标密集和无目标负样本。结果同时保存原图和带文字框的截图，并逐张记录正确、漏字、错字和空结果。

## 通过条件

- 清晰印刷中文和数字显示能够稳定识别。
- 看不清或没有文字时允许低置信度或空结果，不允许凭空猜字。
- 报告模型加载时间、单次推理平均值、P50、P95，以及空载、加载后和推理峰值的 App 总 PSS。

Harmony 试验入口通过原生 Lite 后端实现 `core/include/lingtouch/inference.h` 的 `InferenceBackend::load/run`。详见[运行说明](../../../apps/harmony/README.md)。
