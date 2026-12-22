# YOLOv8s COCO 端侧实测

## Harmony 试测

使用比赛版 c4ai-final 的 yolov8s_640x480_ms2.1.0.ms，试验资源名 coco.ms。输入 RGB FP32 NHWC [1,480,640,3]，输出 [1,84,6300]。覆盖 COCO 80 类，只有八类有前期调参参考。复用已有 MS，本轮未重新转换。

MatePad Pro + CS30 反馈鼠标和手机容易找到，杯子能检出但与椅子一样较难稳定找到。连续测试中鼠标表现好。钥匙不在 COCO 中，面板文字交由 OCR。未采集平板单次耗时、内存或对应截图。后续按目标大小和拍摄距离分组复测。

## 早期 Android 基准

## 模型与配置

| 项目 | 值 |
|---|---|
| 模型 | 官方 `yolov8s.pt`，COCO 80类 |
| 输入 | RGB，640×480 |
| ONNX | FP32，opset 17，输出 `1×84×6300` |
| 计算量 | 约 21.5 GFLOPs |
| 测试阈值 | 统一 0.25；生产寻物可继续使用已实测的类别阈值 |
| NMS IoU | 0.45，按类别 NMS |
| 端侧后端 | ONNX Runtime 1.22 CPU，4线程 |

## vivo S30 Pro mini

12 张固定 CS30 RGB 图片均在手机本地运行，每张连续推理 5 次，未调用网络接口。

| 平均 P50 | P50 范围 | 平均 P95 | P95 范围 | 稳态总 PSS |
|---:|---:|---:|---:|---:|
| 约 283 ms | 282–287 ms | 约 289 ms | 283–329 ms | 界面约 232 MiB；`dumpsys` 约 234 MiB |

与同设备同输入的候选相比，普通 YOLOv8s 比 YOLO-World（约 317 ms）快约 11%，比 YOLOE（约 390 ms）快约 27%。这些内存值均为整个基准 App 总 PSS，不是模型张量独占内存。

## 识别结果摘要

- scene-01：检出苹果、橙子、瓶子；漏香蕉。瓶子只有约 0.25。
- scene-05：苹果、香蕉、橙子、杯子、瓶子均正确检出，是正常无遮挡场景的代表。
- scene-18：遮挡的瓶子和香蕉均漏检；检出的 laptop、chair 是画面内真实物体。
- scene-24：检出杯子，但遮挡鼠标和瓶子漏检。
- scene-37：正确检出橙子和椅子，没有把不存在的苹果报出来，但香蕉漏检。
- scene-21：清单标为无目标，但图片内存在明显椅子/椅背、电视等真实 COCO 物体。因此该图可以作为“指定水果/杯瓶不存在”的负样本，不能作为 chair 的严格负样本。

## 阶段结论

- 对 COCO 已包含的常见类别，普通 YOLOv8s 是当前三种检测模型中速度和稳定性最好的主模型。
- 它仍不能解决严重遮挡，且 COCO 不包含钥匙、家电按钮、旋钮等精细目标。
- 应作为常见类别主检测器；开放词汇模型只做不支持类别的候选召回，并增加目标存在性验证。
- 当前图片缺少完整框级标注，不能据此编造 mAP；只能报告逐场景检出、漏检和误检。

## 证据

- `evidence/vivo-01.png`（scene-01）、`vivo-02.png`（scene-05）、`vivo-06.png`（scene-18）、`vivo-08.png`（scene-24）、`vivo-11.png`（scene-37）：无遮挡、遮挡和负样本代表场景截图。
- 同名 XML：P50、P95、PSS 和检测数量。
- `evidence/vivo-meminfo.txt`：`adb shell dumpsys meminfo` 原始摘要。

Harmony 试验入口通过原生 Lite 后端实现 `core/include/lingtouch/inference.h` 的 `InferenceBackend::load/run`。详见[运行说明](../../../apps/harmony/README.md)。
