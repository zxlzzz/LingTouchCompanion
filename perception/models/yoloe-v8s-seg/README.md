# YOLOE-v8s-seg 端侧实测

## 模型与用途

- 任务：根据物品名称检测并分割日常物品、按钮和旋钮。
- 输入：RGB，固定为 640×480。
- 离线方式：提示词在导出 ONNX 时固化，设备运行时不调用网络接口。
- 当前固定词表：`key, cup, bottle, cell phone, mouse, chair, apple, banana, orange, button, power button, rotary knob, switch, washing machine panel, dryer icon`。
- 重要限制：当前 ONNX 不能在 App 运行时任意输入新名称；增加名称需要重新生成提示嵌入或重新导出。

## 配置

| 项目 | 值 |
|---|---|
| 权重版本 | `yoloe-v8s-seg` |
| ONNX opset | 17 |
| 输入尺寸 | 640×480 |
| 精度 | FP32 |
| 计算量 | 约 30.9 GFLOPs |
| 置信度阈值 | 0.20（候选筛选值，尚未通过负样本校准） |
| NMS IoU | 0.45 |

## vivo S30 Pro mini

独立离线测试 APK `com.lingtouch.yoloebenchmark` 已成功构建并安装。12 张固定图片均在手机本地运行，每张连续推理 5 次，未调用网络接口。

| 后端 | 加载 ms | 平均 ms | P50 ms | P95 ms | 总 PSS MiB |
|---|---:|---:|---:|---:|---:|
| ONNX Runtime 1.22 CPU，4线程 | 未单独计入 | 约 390 | 389–392 | 393–474（均值约 404） | 界面约 232；`dumpsys` 稳态约 234 |

YOLOE 的各图 P50 基本稳定在 389–392 ms，约比同设备 YOLO-World 的 317 ms 慢 23%。`dumpsys meminfo` 的稳定总 PSS 约为 239,800 KiB（约 234 MiB）；界面内采样约 232 MiB。两者都是整个基准 App 的总 PSS，不冒充模型张量独占内存。

## 12 张统一图片预检

下面是端侧测试前使用相同 ONNX、相同词表所做的桌面预检。它只能用于候选筛选，不等同于手机端性能结果，也不是正式 mAP。

| 场景 | 真实目标摘要 | 主要结果 | 判断 |
|---|---|---|---|
| 01 | 苹果、香蕉、橙子、瓶子 | cup 0.68、orange 0.57、apple 0.56；漏瓶子和香蕉 | 不通过 |
| 05 | 苹果、香蕉、橙子、瓶子、杯子 | cup 0.64、apple 0.62、orange 0.44、bottle 0.28 | 部分通过，漏香蕉 |
| 09 | 椅子、苹果 | chair 0.84、apple 0.63 | 通过 |
| 12 | 杯子、瓶子、手机、橙子 | cup 0.67、phone 0.66、chair 0.64、bottle 0.25 | 有明显椅子误报 |
| 14 | 多类目标、椅子遮挡 | chair 0.82、cup 0.63、phone 0.60、apple 0.59、bottle 0.53 | 部分通过，漏鼠标等 |
| 18 | 遮挡瓶子、遮挡香蕉 | chair 0.71、cup 0.33；两目标均漏检 | 不通过 |
| 21 | 清单标为无目标，但画面含明显椅子/椅背 | chair 0.87、switch 0.42、cup 0.35、bottle 0.23 | chair 不能算严格误报；其他候选需补干净负样本复核 |
| 24 | 遮挡鼠标、瓶子、遮挡杯子 | cup 0.83；mouse 0.16、bottle 0.13 | 不通过 |
| 32 | 苹果、橙子、香蕉、椅子 | orange 0.72、chair 0.54、apple 0.50；漏香蕉 | 部分通过 |
| 33 | 橙子、苹果、遮挡椅子 | chair 0.66、apple 0.55、orange 0.43 | 通过，但有额外低分候选 |
| 37 | 橙子、香蕉、椅子 | orange 0.43、chair 0.39；apple 0.28 误报，漏香蕉 | 不通过 |
| 38 | 遮挡椅子 | chair 0.43 | 通过 |

## 阶段结论

- 优点：除检测框外还能输出分割掩码，后续生成只凸起目标轮廓的点阵更直接。
- 问题：scene-21 的负样本标注与画面中的椅子/椅背冲突，不能用其计算 chair 假阳性；但该图仍出现 switch、cup、bottle 等无关候选，且其他遮挡场景存在漏检。
- 遮挡香蕉、瓶子和鼠标表现不足；当前准确性没有优于 YOLO-World。
- 结论：暂不作为独立寻物主模型，仅保留为“开放词汇分割候选”；必须加入目标存在性验证后才能考虑兜底使用。

## 真机证据

- `evidence/vivo-01.png`（scene-01）、`vivo-04.png`（scene-12）、`vivo-06.png`（scene-18）、`vivo-08.png`（scene-24）、`vivo-11.png`（scene-37）：代表性逐图检测截图。
- 同名 XML：包含场景名、P50、P95、PSS 和检测数量的原始 UI 数据。
- `evidence/vivo-meminfo.txt`：每张图推理后由 `adb shell dumpsys meminfo` 取得的总 PSS/RSS。

## 与统一接口的关系

后续若接入，由平台后端实现 `core/include/lingtouch/inference.h` 中的 `InferenceBackend::load/run`。本轮提交候选实测记录，不合并进 App。
