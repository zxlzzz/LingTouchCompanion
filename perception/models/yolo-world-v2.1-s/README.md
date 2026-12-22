# YOLO-World 端侧适配与寻物验证

## 当前结论与版本

[YOLO-World S](https://docs.ultralytics.com/models/yolo-world/) 保留用于空调遥控器和对照测试。其余扩展目标默认用 [M 版](../yolo-world-v2.1-m/README.md)。MatePad 试测中 S 能找到空调遥控器和眼镜（一次显示 37%），放大后仍未找到钥匙。640×480、15 词对应早期安卓基准。

| 版本 | 输入与输出 | 产物 |
|---|---|---|
| Android S | RGB FP32 NCHW [1,3,480,640]，按 15 类检测头推算 [1,19,6300] | ONNX 已导出 |
| R3 S | RGB FP32 NCHW [1,3,640,640]，输出 [1,18,8400]，4 个框参数加 14 个类别分数 | yolov8s-worldv2.pt → yolov8s-worldv2.onnx → world14.onnx → world14.ms |
| M | 同 R3 | yolov8m-worldv2.pt → ONNX → world14m.ms |
| L | 同 R3 | yolov8l-worldv2.pt，仅 PT |

最初 80 类导出对应 [1,84,8400]。转换曾在 /model.22/dfl/conv/Conv 报 InferShape failed。R3/patch.py 以 Mul 和 ReduceSum 计算 DFL 加权和，将仅设下界的 Clip 换为 Max。Lite 2.3.1 转换与 Linux 回放通过，见 R3/convert.log、R3/sha256、R3/offline5/results.log。五图 PT 与 MS 目标峰值最大差低于 0.001 个百分点。

| R3 词表，最高分 % | 黑柄钥匙 | 银色钥匙 | 展开眼镜 | 折叠眼镜 | 插排 |
|---|---:|---:|---:|---:|---:|
| S | 1.04 | 0.35 | 26.29 | 4.81 | 0.02 |
| M | 0.84 | 0.23 | 83.26 | 65.33 | 0.08 |
| L | 0.41 | 0.17 | 43.92 | 31.41 | 0.66 |

安卓 S 单次约 317 ms，稳态 App PSS 约 211 MiB。MatePad R2 用户反馈钥匙和眼镜漏检，杯子走 COCO，面板文字走 OCR。各版 MatePad 单次耗时、内存和 R3 截图均待补。下一步复测 M 的眼镜正负例和设备开销。见 [跨模型说明](../README.md)。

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

Harmony 试验入口通过原生 Lite 后端实现 `core/include/lingtouch/inference.h` 的 `InferenceBackend::load/run`。详见[运行说明](../../../apps/harmony/README.md)。

### R3 固定词表试验
MatePad 用户反馈 R2 杯子、面板可用，钥匙和眼镜均漏检。R3 未在 MatePad 编译或测量耗时和内存。
仅第 7 号通道改为 pair of glasses，保持 keys、顺序和 30% 阈值。Linux 专用原生模块回放 7 项输出与 R2 一致。可输入放大眼镜或放大钥匙进行中心裁剪，单次调用。
R3/base.log 与 new.log 的 0–2 分别对应 Wikimedia 的 2023_Okulary_korekcyjne.jpg、Key_anatomy.jpg、Solex_99_30_padlock_with_keys_(DSCF2659).jpg，3–8 见 sources，9–10 为杯子和遥控器。样图不随包分发。眼镜样图 0 从 13.96% 到 58.78%，6 仅 15.31%。钥匙样图 1–5 均未过阈值。alternative 同时改钥匙提示词导致空调遥控器降到 29.93%，未采用。下一步采集 CS30 正负样本评估专项训练。

### 5 张用户照片与新版 CS30 验收
R3/offline5/results.log 按文件名升序，依次为黑柄钥匙、银色钥匙、展开眼镜、折叠眼镜、插排。原图为 3072×4096 或 4096×3072，未确认相机来源。Linux CPU 以 R3 14 类词表和相同 640 方形输入比较 PT、原始 ONNX、修补 ONNX、MS。RESULT 为目标通道最高分（%），末列为所有类别分数 PT 与 MS 最大绝对差（0–1）。五图均未过 30%，首图最高分落在挂扣附近。未将用户照片加入仓库。
main 347009c 中 camera_napi.cpp 请求彩色 960×540，深度 640×480。Trial 读取实际 JPEG 尺寸。16:9 等比缩放后有效区域为 640×360，COCO 上下各补 60，World 与 OCR 检测上下各补 140。wide.log 仅验证 Linux 合成空帧输入，不含相机解码或 OCR 识别。
待验收：MatePad + 新 CS30 记录实际彩色和深度宽高、同步时间与标定。用中央和四角目标确认反变换及深度配准，不能直接把彩色框索引当深度坐标。复测钥匙、眼镜、插排、杯子、面板小字及负例，保存原始帧、框、分数、耗时与内存。旧图结果单列。
sizes.log 为 S/M/L 原始 PT。各规格依次测试五组词表，每组同时替换钥匙、眼镜、插座提示词，编号 0–4 同上。分数为百分数，框为归一化左上右下。L 只测了 PT，M 转换记录见独立目录。
