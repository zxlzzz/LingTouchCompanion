# YOLO-World-V2.1-S 端侧实测

## 模型与用途

- 任务：按文本名称检测日常物品、按钮和旋钮。
- 输入：RGB，固定为 640×480。
- 提示词：见 [统一实测规范](../edge_benchmark_protocol.md)。
- 离线方式：固化测试词表后导出 ONNX；设备运行时不调用网络接口。
- 重要限制：本轮导出模型使用固定词表；不把固定词表能力误写成完全动态输入任意名称。

## 动态开放词汇与固定 ONNX

- YOLO-World 原始 `.pt` 模型支持在运行时调用 `set_classes([用户输入])`，因此可以尝试 COCO 80 类之外的任意文本名称，不需要为每个名称重新训练。
- `tools/run_routed_detector.py` 已验证动态路径：COCO 80 类优先走普通 YOLO，`key` 等非 COCO 名称走 `yolo-world-dynamic`；无对应目标时返回 `found=false`。
- 当前手机性能表使用的是固定 15 词 ONNX。普通 ONNX 导出会把当前文本嵌入固化，所以这份手机数据不能证明端侧已经支持任意词汇。
- 真正的 MatePad 开放词汇版本需要同时部署 CLIP 文本编码器与检测器，或实现可缓存的文本嵌入输入。首次电脑运行下载的 CLIP 权重约 338 MB，端侧耗时和内存尚待实测。
- “开放词汇”表示可对训练类别外的任意文本做零样本尝试，不表示所有现实物品都一定能被准确检出；仍需正样本、负样本和拒识阈值验证。

## 配置

| 项目 | 值 |
|---|---|
| 权重版本 | `YOLO-World-V2.1-S` |
| ONNX opset | 17 |
| 输入尺寸 | 640×480 |
| 精度/量化 | FP32，未量化 |
| 固化词表 | `key, cup, bottle, cell phone, mouse, chair, apple, banana, orange, button, power button, rotary knob, switch, washing machine panel, dryer icon` |
| 置信度阈值 | 0.20（候选能力摸底值，不是最终生产阈值） |
| NMS IoU | 0.45，按类别 NMS |

## 真机效率

| 设备 | 后端 | 平均 ms | 各图 P50 ms | 各图 P95 ms | 稳定总 PSS MiB | 加载瞬时总 PSS MiB |
|---|---|---:|---:|---:|---:|---:|
| MatePad Pro | MindSpore Lite/待确认 | TBD | TBD | TBD | TBD | TBD |
| vivo S30 Pro mini（Android 16） | ONNX Runtime 1.22 CPU，4 线程 | 317 | 310–342 | 313–367 | 约 211 | 约 348 |

Android 数值来自 12 张固定测试图，每张连续运行 5 次。稳定 PSS 是冷启动后完成一张图 5 次推理后的 `dumpsys meminfo` 总 PSS；加载瞬时 PSS 包含模型字节数组尚未被 GC 回收的短暂峰值。二者都属于整个基准 App，不冒充模型张量的独占内存。

## 识别结果

| 测试项 | MatePad Pro | Android 手机 | 证据 |
|---|---|---|---|
| 钥匙 | TBD | 本批图片没有钥匙正样本，不能下结论 | `evidence/` |
| 杯子/水杯 | TBD | 多个无遮挡样本可检出；在非杯目标上存在误检 | `evidence/vivo-scene-05.png` 等 |
| 瓶子 | TBD | 普通样本可检出；scene-01 与遮挡 scene-18 漏检，scene-32 有误检 | `evidence/vivo-scene-01-canonical.png`、`vivo-scene-18.png` |
| 手机 | TBD | scene-12、14 可检出；scene-18、24 出现误检 | `evidence/vivo-scene-12.png`、`vivo-scene-18.png` |
| 鼠标 | TBD | scene-24 遮挡鼠标可检出；scene-14 漏检 | `evidence/vivo-scene-14.png`、`vivo-scene-24.png` |
| 椅子 | TBD | 多个样本可检出；scene-21 清单虽标为无目标，但画面存在明显椅子/椅背，不能作为 chair 严格负样本 | `evidence/vivo-scene-21.png` |
| 苹果/橙子 | TBD | 无明显遮挡时总体可检出；scene-37 把不存在的苹果误检为约 0.46 | `evidence/vivo-scene-37.png` |
| 香蕉 | TBD | 普通样本分数偏低，遮挡 scene-18 漏检 | `evidence/vivo-scene-18.png` |
| 按钮/电源按钮 | TBD | 本批图片无明确正样本，不能下结论 | `evidence/` |
| 旋钮/开关 | TBD | 本批图片无明确正样本，不能下结论 | `evidence/` |
| 目标不存在 | TBD | 尚未充分证明：scene-37 对不存在的 apple 仍报约 0.46；scene-21 对 chair 的标注有歧义，需补拍干净负样本 | `evidence/vivo-scene-37.png` |

### 阈值结论

- 不能用一个统一阈值解决当前错误：例如 scene-37 对不存在的 `apple` 仍报约 0.46，而部分真实遮挡目标分数更低，正负候选存在重叠。
- 也不应只按类别设置更高阈值后声称问题已解决；这样会直接漏掉遮挡目标。
- 因此当前 YOLO-World-V2.1-S 可作为速度合格的候选基线，但在该数据集上不能单独承担“目标不在画面时必须不误报”的寻物要求。

## 与统一接口的关系

后续接入时由平台后端实现 `core/include/lingtouch/inference.h` 的 `InferenceBackend::load/run`；本轮只做模型实测，不合并进 App。
