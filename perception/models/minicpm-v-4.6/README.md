# MiniCPM-V 4.6 端侧实测

## 模型与用途

- 任务：理解家电面板文字、图标、按钮位置和旋钮关系。
- 版本：1.3B，GGUF Q4_K_M；视觉投影器为 F16。
- 运行方式：官方 Android/HarmonyOS 离线示例，模型下载完成后断网测试。
- 不把生成式回答当检测框使用；它负责面板语义理解，目标定位仍应由检测模型完成。

## 固定问题

问题见 [统一实测规范](../edge_benchmark_protocol.md)。温度设为 0，单图单轮对话，避免上下文污染下一张图片。

## 真机效率

| 设备 | 后端 | 加载 ms | 首字 ms | 完整回答 ms | 增量峰值 PSS MiB |
|---|---|---:|---:|---:|---:|
| MatePad Pro | llama.cpp-omni | TBD | TBD | TBD | TBD |
| Android 手机 | llama.cpp-omni | TBD | TBD | TBD | TBD |

### vivo S30 Pro mini 兼容性实测（2026-12-03）

- 设备：vivo S30 Pro mini（系统型号 `V2465A`），Android 16 / API 36，`arm64-v8a`，物理内存约 15.0 GiB。
- App：官方 `MiniCPM-V-demo-Android-v2.6.apk`，包名 `com.tianchi.minicpmv`，版本 2.6（versionCode 18）。
- 模型：MiniCPM-V-4.6 Q4_K_M（1.2B）及 F16 `mmproj`；下载后的视觉文件通过 App 自带 MD5 校验。
- 空载内存：TOTAL PSS 82,460 KiB（约 80.5 MiB）；下载阶段 TOTAL PSS 117,323 KiB（约 114.6 MiB）。
- 结果：**不兼容，无法进入推理阶段**。每次加载视觉投影模型时稳定触发 native `SIGABRT`，因此单次推理耗时、推理峰值内存和准确率不能填写。
- 崩溃位置：`libggml-base.so` 的 `ggml_backend_sched_split_graph`，由 `libmtmd.so` 的 `clip_model_loader::warmup` / `mtmd_init_from_file` 调用；最终来自 `LlamaEngine_loadMmproj`。
- 源码核对：官方 App 自动探测 GPU/IGPU 并设置 `mparams.use_gpu = true`，UI 没有关闭视觉 GPU 预热的选项。后续可单独构建强制 CPU 的 APK 复测，但该结果不能与官方包结果混写。

结论：该官方构建在本机上不具备可部署性，不能作为 vivo S30 Pro mini 的候选最终方案；这不是模型准确率结论。

## 识别结果

### vivo S30 Pro mini 纯 CPU 复测（2026-12-04）

- 另行构建 `com.tianchi.minicpmv.cpu`，强制 `use_gpu=false`，并禁用可选的 armv8.6/GPU 路径。
- MiniCPM-V 4.6 Q4_K_M 与 F16 `mmproj` 下载后，加载视觉投影模型时仍触发 native `SIGABRT`。
- 栈顶仍为 `ggml_backend_sched_split_graph`，调用链为 `clip_model_loader::warmup` → `mtmd_init_from_file` → `LlamaEngine_loadMmproj`。
- 因而问题不是单纯的 GPU 调试层或 GPU 后端冲突；本机无法取得单次推理耗时与推理峰值内存。
- 证据：`evidence/vivo-s30-pro-mini-cpu-probe-crash.txt`。

结论：停止在 vivo S30 Pro mini 上继续投入 MiniCPM-V 4.6 Android 当前实现，将它保留为“不兼容候选”的实测记录，并转测其他端侧模型。

| 测试项 | MatePad Pro | Android 手机 | 证据 |
|---|---|---|---|
| 中文面板文字 | TBD | TBD | `evidence/` |
| 电源图标 | TBD | TBD | `evidence/` |
| 烘干/模式图标 | TBD | TBD | `evidence/` |
| 按钮左右/上下位置 | TBD | TBD | `evidence/` |
| 旋钮及刻度关系 | TBD | TBD | `evidence/` |
| 文字或图标看不清时拒绝猜测 | TBD | TBD | `evidence/` |
| 钥匙、杯子等场景描述 | TBD | TBD | `evidence/` |

## 与统一接口的关系

后续若整合，不能直接套用张量式 `InferenceBackend` 输出；应为 `llama.cpp-omni` 增加适配层，或沿用 `inference.h` 中面向生成任务的接口设计。本轮只做候选模型实测。
