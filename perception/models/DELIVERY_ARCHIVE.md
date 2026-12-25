# 端侧模型交付归档

本档案汇总 [PR #17](https://github.com/zxlzzz/LingTouchCompanion/pull/17) 和后续本地适配。PR 对应提交 `e6a0a29`，本地交付分支为 `codex/upstream-interface`。测试照片、截图压缩包和安装包通过下列路径查找。

## 模型对比与验证

| 能力 | 已有结果 | 证据 |
| --- | --- | --- |
| 常见物品寻物 | YOLOv8s COCO 在 vivo 和 MatePad 上已测试。鼠标、杯子等有实测记录，遮挡会漏检，词表不含钥匙。 | [COCO](yolov8s-coco/README.md) |
| 扩展词表寻物 | World S/M 补充 COCO 的词表。已有 MatePad 试测和 Android World M 照片跑分。YOLOE 保留为对照。 | [World S](yolo-world-v2.1-s/README.md)、[World M](yolo-world-v2.1-m/README.md)、[YOLOE](yoloe-v8s-seg/README.md) |
| 面板读字 | PP-OCRv6 Tiny 双端离线跑通。Android 遥控器样例有 14 项中 13 项正确的记录，液晶温度和小字仍会漏识别。 | [PP-OCR](ppocrv6-tiny/README.md) |
| 图标理解 | MiniCPM 真机尝试在预热阶段失败。电源、升降温等图标的语义识别仍待可用模型和实测。 | [MiniCPM](minicpm-v-4.6/README.md) |

[模型对比总览](README.md) 收录 Android 耗时、进程 PSS 和准确性结果。[MatePad 实测汇总](harmony-trial/README.md) 收录加载、单次推理、25 次重复推理的 P50/P95 和 PSS。个别模型 README 中较早的 MatePad 缺数据描述，以汇总表和原始截图为准。

- MatePad 原始截图位于 `D:/QQ/downloads/` 下的 `coco1.zip`、`worlds1.zip`、`worldm1.zip` 和 `ocr1.zip`。
- Android World M 独立照片跑分的 CSV、PSS 与截图位于 `D:/大学材料/陈宣羽/竞赛/灵触·随行/model-benchmark/perception/models/yolo-world-v2.1-m/android-evidence/`。按已确认的验收范围沿用该组数据。

## 双端源码与安装包

| 版本 | 内容 |
| --- | --- |
| `5e5ca10` | 原始 Android 本地存档 |
| `d33c589` | Android 共用 ONNX Runtime、OCR 和单帧寻物修复 |
| `b376874` | 双端入口及同帧水平距离 |
| `6e75d9b` | 接入上游张量规格、寻物状态和 OCR 接口定义 |
| 本归档提交 | Android 按钮样式统一、单帧寻物结果去重及本交付索引 |

以下路径指向共享 OCR 验证包。历史验收包的哈希可从 Git 历史中的归档表查阅。

| 包 | 工作树相对路径 | SHA-256 |
| --- | --- | --- |
| Android APK | `apps/android/app/build/outputs/apk/debug/app-debug.apk` | `e5d6ee3b8871b22ee9173b07ef2fed34b651028036dd69e5ff91509f12b73dc8` |
| MatePad 签名 HAP | `apps/harmony/entry/build/default/outputs/default/entry-default-signed.hap` | `4134225aca181b95287cea83360b9473c5a5a54a4e8797a56e8866f87f1ff965` |

前一版 Android APK 已由用户确认验收成功。MatePad 已完成单帧寻物、读面板与跑分。表中的共享 OCR 验证包均已构建，待双端真机回归。

## 模型下载

模型下载和校验统一使用 `python perception/models/tools/prepare_vision.py all`。
可把 `all` 换成 `android` 或 `harmony`，加 `--verify-only` 可离线核对已有文件。
三个 Android 寻物权重及原有的鸿蒙和 OCR 资源均在 [edge-vision-v1](https://github.com/cxy0322/LingTouchCompanion/releases/tag/edge-vision-v1)。

## 待续事项

- MatePad 深度帧计数上涨但预览全黑，连续寻物提示深度不可靠。需采集有效深度比例和目标框内深度，再验证已知近远距离。
- MatePad 普通单帧入口已迁到 C++ `FindView`，新 HAP 待真机复测。跑分和手动 S/M、放大仍走原试测路径。
- 两端正式读面板已接入共享 C++ `TextReader`。需用同一块面板复测文字和数字，记录错漏。原 OCR 跑分沿用原试测入口。
- 单帧结果播报同步及最终冷启动回归待做，PR #17 留待最终交付更新。
