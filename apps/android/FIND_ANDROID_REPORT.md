# Android 寻物演示交付报告

本轮未生成 APK：检查的本机目录没有可用的 Android SDK/NDK、AGP 8.7.3 或 ORT Android AAR；现有 Gradle 还受到本机 JBR 25 / JDK 8 类库访问限制。请在你自己的、能联网的 PowerShell 原样运行：

```powershell
Set-Location 'C:\Users\Hsinlung\Desktop\LingTouchCompanion'
powershell -NoProfile -ExecutionPolicy Bypass -File .\apps\android\tools\build-find.ps1
```

成功后 APK 位于 **C:\Users\Hsinlung\Desktop\LingTouchCompanion\apps\android\app\build\outputs\apk\debug\app-debug.apk**。脚本打印实际字节数和 SHA-256；本轮没有产物，不能报告大小或声称 APK 编译通过。脚本已做 PowerShell 语法检查，但联网下载、完整安卓编译尚未执行。

脚本自动准备项目内 Temurin JDK 21、Android SDK 35 / Build Tools 35.0.0、NDK 27.0.12077973、CMake 3.22.1，使用工程既定 Gradle 8.11.1、AGP 8.7.3、Kotlin 2.0.21，下载 ORT 1.20.0 桌面 jar 和安卓 AAR。先执行会话测试、精确版本的生产模型代码照片对照，再构建及检查 APK 中的模型、ARM64 JNI/libusb/ORT 库。数据和依赖齐备后可加 `-Offline` 重复构建。已有合适 SDK/JDK 时可传 `-SdkRoot '目录' -JavaHome 'JDK21目录'`。

## 验收状态（2026-11-12）

| 项目 | 本轮结果 | 证据及界限 |
|---|---|---|
| APK | 尚未生成 | SDK/NDK/安卓依赖缺失；构建环境原始错误见下文；不以 JNI 或 Kotlin 单独编译代替 APK 编译 |
| 26 张杯子照片 | 离线对照通过：24 张检出；距离、near、格距、54 格形状全部一致 | Android 生产 Java 预处理/后处理 + 本机 ORT 1.20.1 CPU + 与 HAP 相同的 C++ finder；APK 最终目标 ORT Android 1.20.0 |
| 精确 1.20.0 Java 模型执行路径 | 尚未执行 | 本地无该 jar/AAR；上面的构建脚本会运行同一个 `FindModel.java`，失败便停止，不会跳过对照继续交付 |
| Kotlin 会话及新板编码 | **1001 项断言通过** | 直接编译、执行应用生产 `FindSession.kt`；908 组 HAP 编码向量逐字节一致 |
| core ctest | **13/13 通过，37.61 秒** | [ctest.log](../../experiment_runs/find_android/ctest.log) |
| core 几何回归 | **15/15 通过** | [core-find.log](../../experiment_runs/find_android/core-find.log) |
| HAP 会话回归 | 原有 `test-find.cjs` 通过 | [harmony-session-tests.log](../../experiment_runs/find_android/harmony-session-tests.log)；本轮未修改 HAP 源码，不重构其会话或 IMU |
| Android JNI | 主机 C++ 语法检查通过 | [jni-syntax.log](../../experiment_runs/find_android/jni-syntax.log)，不等于 ARM64 NDK 链接通过 |

## 实现

### 取流、模型、几何

保留既有 USB 授权、`UsbManager.openDevice` 文件描述符、`libusb_wrap_sys_device` 和前台服务。每次开相机前启用彩色，底层实际使用 `active_startup_step` 的复合 RGBD 启动表。相机访问串行，USB 断开立即作废会话中的在途结果并清平；取流期间持有原有唤醒锁，界面保持亮屏。

新增 JNI `nativeLatestFindPair` 持有完整 `ColorPair`，直到该次识别和所有候选测距结束。帧号校验防止彩色与后续深度混用，`ageMs` 使用同一单调时钟；不会取一个“最新深度”凑前一张 JPEG。

模型采用既定的 ONNX 备选：本机模型下载目录只有 Windows Lite 包，没有找到可离线使用的 Android Lite 包。复制现有 `experiment_runs/find_v8s/yolov8s_640x480.onnx` 为 APK 资产，未重新训练或下载权重：

- 资产：[yolov8s_640x480.onnx](app/src/main/assets/models/yolov8s_640x480.onnx)，44,798,371 字节。
- SHA-256：`f6eb06db094332baf65299de8e705f589729ad4023d4f3e5215517412476985d`。
- 固定 VGA RGB，直接 /255，NCHW [1,3,480,640]，无 letterbox；输出 [1,84,6300]。
- CPU FP32，4 个 intra-op 线程、1 个 inter-op 线程、顺序执行，未启用 NNAPI 或量化。
- 只读按钮选定的 COCO bottle=39 或 cup=41 分数；阈值来自 core 配置，当前 .15；同类 NMS .45，最多 10 个框。

[FindDetector.kt](app/src/main/java/com/lingtouch/companion/FindDetector.kt) 只解 JPEG；[FindModel.java](app/src/main/java/com/lingtouch/companion/FindModel.java) 执行模型；[FindDetection.java](app/src/main/java/com/lingtouch/companion/FindDetection.java) 负责预处理和框后处理。精确版本桌面重放直接调用相同的 FindModel，避免另写推理业务。ORT 1.20.0 的缓冲区及 Session API 按[官方版本源码](https://github.com/microsoft/onnxruntime/tree/v1.20.0/java/src/main/java/ai/onnxruntime)核对；安卓 AAR 按[官方安装方式](https://onnxruntime.ai/docs/install/)接入。

JNI 直接调用 `Engine::locate_find`，沿用现有深度连通簇、支撑面投影、凸包实心、长条中线、三帧形状合并、朝向平滑及格距锁定。探测候选时 temporal=false；确认后 temporal=true，换目标/丢失/重连时 reset=true。没有在 Android 写另一套几何算法，亦未改 core 配置或 IMU。

基准/按类的切换仍只有 `core/config/lingtouch_defaults.conf` 中的 `FIND_USE_CLASS_OVERRIDES`：默认 true；改为 false 后重新构建即可退回通用基准。杯/瓶覆盖值仍等于基准，没有编造拟合值。Kotlin 通过 nativeConfigText 读取实际编入的配置；测试覆盖了按类确认次数以及切回基准确实影响会话。

### 会话、播报、界面和手柄

[FindSession.kt](app/src/main/java/com/lingtouch/companion/FindSession.kt) 是 ArkTS 会话的 Kotlin 移植，不改 HAP。最近三帧中两次命中才确认，确认前按连续关联和几何最近选择；确认后按 IoU > .15 保持同一目标，同类其它候选不能抢走锁。漏检一秒内保留，过期清平并重新确认；过老曝光（>500ms）及超过保持时限才结束的推理被拒绝。远距或形状尚未建好都发送全平帧。

取消、切换按钮、关闭、相机断开会增加 generation，使旧推理不能改写当前目标。看门狗每 200ms 处理清平；方向/距离引导间隔至少 3 秒。只有手柄完成通知对应当前需要的帧、目标仍新鲜且 near/shape_ready 均为真，才播“已在手柄上显示”；写成功或等待超时都不冒充显示完成。断线重连不会先重发一个已经过期的凸起形状。

[FindController.kt](app/src/main/java/com/lingtouch/companion/FindController.kt) 用单工作线程串行推理和 native 定位；TTS 用系统中文引擎，QUEUE_FLUSH 避免指令排队。未接语音识别，不申请麦克风。销毁时先清平，等待正在运行的 native 工作结束后才释放引擎。

[MainActivity.kt](app/src/main/java/com/lingtouch/companion/MainActivity.kt) 只有大字播报、**找杯子 / 找瓶子**、连接相机和连接手柄两个入口。没有点阵镜像，没有“测试/模拟/调试”字样。系统返回键结束会话并清平；手柄 0x04 按键重复当前播报。

[NewBoardFrame.java](app/src/main/java/com/lingtouch/companion/NewBoardFrame.java) 与 HAP 的方向 A、9×6 主阵完全相同：10 字节，最多同时凸起 20 点，超出时从近到远、从中间向两边保留。寻物始终将第 10 字节的六个信号位清零。908 组向量包括 54 个单点位置和随机的未知格/信号开关组合，逐字节一致；全凸输入确实只保留 20 点。

HandleLink 继续使用 FFE0/FFE1/FFE3 与 0x01 完成事件，只允许 10 字节新板帧；一次仅一帧在途，保留最新待发帧，1500ms 超时通知失败。扫描按 FFE0 **或** LingTouch-PCB12 名称匹配；断开后 3 秒重连，旧 GATT 回调及取消后的扫描不能误更新新连接。原 IMU 输入类和 core 的 IMU 实现未改。

## 照片对照：实测到的

离线命令（仓库根目录）：

```powershell
& 'D:/anaconda/envs/LING/python.exe' -B apps/android/tools/evaluate-android.py
& 'D:/anaconda/envs/LING/python.exe' -B apps/android/tools/evaluate-android.py --capture 20261111_224657 --target banana
powershell -NoProfile -ExecutionPolicy Bypass -File apps/android/tools/test-find.ps1
& 'D:/DevEco Studio/sdk/default/openharmony/native/build-tools/cmake/bin/ctest.exe' --test-dir build/core-find-win32 --output-on-failure
```

电脑本轮可用的是 `D:/anaconda/envs/mid/python.exe` 的 **ORT 1.20.1 CPU**。先用 LING/OpenCV 解照片，再运行 Android 生产 FindDetection 的 RGBA→NCHW 和框解码代码，随后使用同一原始 ONNX 和同一个 core finder。对照基准为上一轮实际 HAP 路径评估的原始 PyTorch 框及当前 core 输出。不是用手工框替代识别，也没有只比图片外观。

| 项目 | 杯子 26 张 | 香蕉 7 张 |
|---|---:|---:|
| 检出 | 24/26 | 6/7 |
| 最大分数绝对差 | 0.0000016863 | 0.0000012924 |
| 最大 xyxy 坐标差 | 0.00006104 px | 0.00003052 px |
| 最大 range 差 | 0 m（JSON 输出精度内） | 0 m（JSON 输出精度内） |
| near / 自动格距差异 | 0 张 | 0 张 |
| 54 格形状异或 | 0 格 | 0 格 |

杯子 004、006 没有达到 .15，与 HAP 基准一致；13–25 全部检出。所有检出的杯子为 2.5cm 格距，最多 13 点，无 20 点截断。shot_010 / 011 的距离为 **1.131664 / 1.048417m，near 均 false**；没有再把近处香蕉的距离层当成远杯子。13–25 的实测横向宽度 7.54–10.49cm、前后长度 5.81–12.45cm，均与上一轮修正后的 HAP 评估一致；这里没有尺量实物真值，不把点云尺寸写成真实杯径。

以下都是单帧独立几何的原始形状点数；实际手柄还受 near、三帧建形和 ACK 门控。特别是 023 虽 range<0.8m，横向不满足 near 门限，实际保持平。

| shot | cup 最高分 | range m | near | 宽×前后长 cm | 格距 cm | 原始凸点 |
|---|---:|---:|---|---|---:|---:|
| 000 | 0.5700 | 1.347286 | false | 8.99 × 7.79 | 2.5 | 7 |
| 001 | 0.7984 | 1.363749 | false | 8.88 × 7.29 | 2.5 | 6 |
| 002 | 0.7049 | 1.449745 | false | 8.22 × 5.65 | 2.5 | 5 |
| 003 | 0.1786 | 1.603071 | false | 9.28 × 7.03 | 2.5 | 5 |
| 004 | 0.0059 | — | — | — | — | 0 |
| 005 | 0.3469 | 1.856235 | false | 10.83 × 7.47 | 2.5 | 7 |
| 006 | 0.0004 | — | — | — | — | 0 |
| 007 | 0.7358 | 1.353817 | false | 7.74 × 6.65 | 2.5 | 6 |
| 008 | 0.7324 | 1.300816 | false | 8.35 × 6.32 | 2.5 | 6 |
| 009 | 0.6208 | 1.186062 | false | 8.10 × 5.42 | 2.5 | 6 |
| 010 | 0.7315 | 1.131664 | false | 8.02 × 7.35 | 2.5 | 5 |
| 011 | 0.7326 | 1.048417 | false | 7.76 × 6.17 | 2.5 | 5 |
| 012 | 0.7016 | 1.207773 | false | 8.25 × 6.43 | 2.5 | 6 |
| 013 | 0.8171 | 0.842083 | false | 8.85 × 10.14 | 2.5 | 11 |
| 014 | 0.7535 | 0.833788 | false | 10.49 × 12.45 | 2.5 | 13 |
| 015 | 0.7905 | 0.729178 | true | 9.67 × 8.60 | 2.5 | 9 |
| 016 | 0.7794 | 0.618031 | true | 8.72 × 6.86 | 2.5 | 6 |
| 017 | 0.8539 | 0.548489 | true | 9.55 × 5.81 | 2.5 | 5 |
| 018 | 0.8473 | 0.507175 | true | 9.05 × 6.38 | 2.5 | 5 |
| 019 | 0.8765 | 0.476516 | true | 9.28 × 6.20 | 2.5 | 5 |
| 020 | 0.8772 | 0.466549 | true | 8.75 × 9.39 | 2.5 | 10 |
| 021 | 0.8606 | 0.412351 | true | 8.29 × 10.42 | 2.5 | 10 |
| 022 | 0.6791 | 0.749030 | true | 8.03 × 10.08 | 2.5 | 8 |
| 023 | 0.6887 | 0.788545 | false | 8.05 × 7.17 | 2.5 | 5 |
| 024 | 0.6340 | 0.833145 | false | 8.42 × 7.63 | 2.5 | 5 |
| 025 | 0.6839 | 0.817087 | false | 7.54 × 8.80 | 2.5 | 6 |

香蕉的实际检测框下，中线点数为 8 / 9 / 8 / 7 / 9 / 未检出 / 10，与现有 HAP 评估逐格相同。005 分数仍约 .01084，未过 .15，不能把它当作 Android 几何退化；上一轮给定框的七张验收及其逐张解释仍在 [FIND_REPORT.md](../harmony/FIND_REPORT.md)。本轮 core 几何没有改动，15 项回归全部通过。

证据：

- 杯子：[comparison.json](../../experiment_runs/find_android/eval_cup_20261112_001823/comparison.json)、[逐帧 PNG 目录](../../experiment_runs/find_android/eval_cup_20261112_001823/)、[运行日志](../../experiment_runs/find_android/evaluate-cup.log)。
- 香蕉：[comparison.json](../../experiment_runs/find_android/eval_banana_20261111_224657/comparison.json)、[逐帧 PNG 目录](../../experiment_runs/find_android/eval_banana_20261111_224657/)、[运行日志](../../experiment_runs/find_android/evaluate-banana.log)。
- Kotlin：[session-tests.log](../../experiment_runs/find_android/session-tests.log)。测试包含 HAP 的二取三（中间漏帧）、ACK 后报显示、短漏保持、过期清平、远距清平、在途取消、旧目标不能覆盖新按钮、拒绝旧曝光、最近连续候选、锁住身份、到期重新捕获；ASR 解析用例改成两目标按钮及无效目标用例，不在 Android 添加不可用的 ASR。

## 构建实测与未完成部分

本轮找到用户 .android 的密钥文件及 .gradle 的 Gradle 8.14.3 缓存；未找到 Android SDK 35、NDK 27、AGP 或 ORT Android AAR。用户提到的 `deliverables/vision/android/cs30-live-1.2.apk` 在此工作副本不存在；没有删除或覆盖它，也没有拿旧 APK 冒充新寻物版本。

直接运行已有 Gradle 的原始错误为：

```text
Could not initialize native services.
  Failed to load native library 'native-platform.dll' for Windows 11 amd64.
```

改用项目内新缓存后走到现有 JBR 的版本错误：`What went wrong: 25.0.2`。换本机 Semeru 8 继续运行则出现 `Cannot access 'java.lang.Object'` / `java.util.Collection` 类库错误。日志：[原缓存](../../experiment_runs/find_android/gradle-offline.log)、[隔离缓存/JBR25](../../experiment_runs/find_android/gradle-offline-isolated.log)、[Semeru8](../../experiment_runs/find_android/gradle-offline-java8.log)。因此构建脚本准备可用 JDK 21 和独立缓存，不要求你手工猜 Java/SDK 位置。

Kotlin 会话的离线编译则已绕过这个环境问题：直接使用缓存中的 Kotlin 2.0.21 编译器，显式指定 Semeru 8 的 rt.jar，执行真实生产 Kotlin 字节码；没有把测试结果当作 APK 编译结果。

**尚未排除的环节有明确边界**：完整 Android 编译/打包尚未运行；ORT 1.20.0 的实际 Java/native 包也尚未运行。本机 1.20.1 的照片一致不能替代 1.20.0 的精确版本验收。构建脚本会取得依赖后调用与 APK 相同的 FindModel.java 重跑两组照片，并核对 APK 资产和 ELF 架构；这些检查不通过便报错停止。当前不声称已在手机完成 USB、BLE 或 TTS 实拍演示。

本轮未 commit、未 push，未修改 core/HAP 寻物行为或 IMU。所有工作在现有未提交成果上完成。
