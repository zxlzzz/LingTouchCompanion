# 2026-11-27 安卓 CS30 适配与测试记录

用户授权完成安卓适配并生成 APK。本轮只改安卓实现及对应测试、说明，没有修改鸿蒙实现，也没有生成鸿蒙安装包。以已经完成短时双流实测的鸿蒙方案为参考，不把鸿蒙测试结果当成安卓长时验收。

## 入口与保持不变的部分

`core/include/lingtouch/modules.h` 的 `SensorAdapter` 接口未改。九个 Android 适配器方法仍调用公共 `Cs30CaptureSession`。接口文件的 SHA256 校验值为：

```text
40679CAB59FE97A75EBFDC53FC67634C6D78567571E94A9F9BDDD07DA6401C3A
```

默认深度 640×480、彩色 960×540 JPEG、现有标定、算法阈值和相机输入帧率保持不变。原生实时目标开启 `-O2`，保留符号和严格浮点选项。现有界面布局、按钮保留，只调整刷新方式和诊断文字。

## 文件与行为

| 位置 | 本轮实现 |
| --- | --- |
| `apps/android/app/src/main/cpp/android_usb_transport.h/.cpp` | Android 授权 FD、32 批固定上限接收队列、独立拼帧交付、状态与长度校验、会话隔离、libusb 具体错误 |
| 同目录 `jni_bridge.cpp` | 只提交算法输入与更新轻量计数；预览通过原有 `get_latest_frame` 按需复制最新组；分通道返回二进制数组；深度统计与摘要 |
| 同目录 `CMakeLists.txt` | JNI 与实时算法目标优化，保持 C++17/严格浮点规则 |
| `apps/android/app/src/main/java/com/lingtouch/companion/StreamService.kt` | 控制操作串行与有界重复提交；保留取消失败的连接；重启完整关闭重开；5 秒性能日志；既有前台服务及 wake lock |
| 同目录 `CameraPreview.kt`、`PreviewGate.kt` | 彩色/深度独立解码；每路最多一个正常任务和一个迟到隔离任务；停止/重连丢弃旧结果，断开清图；不回收已展示且渲染线程可能仍使用的 Bitmap |
| 同目录 `MainActivity.kt`、`NativeCore.kt` | JNI 对接、状态与预览继续每 200 ms 轮询，长诊断每秒格式化，栅格行只在内容变化时改写 |
| `core/tests/test_android_usb_transport.cpp` | 编译真实安卓传输实现，仅模拟 libusb/系统边界，11 个故障与生命周期用例 |
| `apps/android/tools/PreviewGateHostTest.kt`、`run_preview_host_test.ps1` | 5 个真实预览门控状态测试，无 Android 图形 SDK 模拟结果 |

USB 完成线程只复制和重提；接收工作线程拼帧并将深度送入既有“处理中一帧＋待处理最新一帧”的算法线程。接收队列满时报告中断并丢弃会话，禁止丢任意 USB 包后继续拼接损坏图像。

停止先撤销交付，再取消 USB 请求，最多等待取消 3 秒、事件线程退出 1 秒；执行中的拼帧交付另通过生命周期屏障退出。取消未排空会返回错误并保留 FD、libusb 句柄和在途缓冲，不新建第二个接收队列。析构时最多保留一个隔离原生 owner，迟到回调真实排空后清理；系统始终不返回时不假报恢复成功。

预览保持原来的最多 5 次/秒，不限制相机输入或算法处理帧率。同一请求中两路来自同一采集组；若一路解码卡住，另一路可继续显示更新的组，两路显示帧号可能不同。任务超时会隔离结果，不会假定系统解码已经结束；两次实际调用都卡住后停止向该路追加任务。

## 官方资料与适配边界

- [Android UsbDeviceConnection](https://developer.android.google.cn/reference/android/hardware/usb/UsbDeviceConnection)：`getFileDescriptor` 面向 native 调用；`claimInterface(force=true)` 可请求断开内核驱动；连接关闭后 FD 不可继续使用。Java 持有唯一连接，原生排空后回调关闭。
- [Android UsbRequest](https://developer.android.google.cn/reference/android/hardware/usb/UsbRequest)：Java 请求用于 bulk/interrupt，因此 CS30 ISO 继续由 libusb 处理。
- [Android UsbManager](https://developer.android.google.cn/reference/android/hardware/usb/UsbManager)：视频类 USB 在目标 Android P 以上涉及 CAMERA 权限；应用保留 CAMERA 与 USB 设备授权。
- [Android 前台服务类型](https://developer.android.google.cn/develop/background-work/services/fgs/service-types)：使用 connectedDevice；相机授权后显式启动前台服务。后台与息屏是否被设备厂商限制须实机测试。
- [Android 16 KB 内存页](https://developer.android.google.cn/guide/practices/page-sizes)：保留 NDK 27 flexible page sizes 配置，同时核验 APK ZIP 和 ELF LOAD 对齐。
- [Synexens 官方 CS30 产品页](http://www.synexens.com/index.php?m=product&a=details&content_id=6)：USB 2.0 Type-C、5V、平均约 0.6A/3W，深度 640×480/320×240。页面列出 Windows/Linux/ROS，不能据此声称有官方 Android SDK。现有 JPEG 双流协议与 960×540 彩色配置来自仓库此前的 SDK 协议分析和鸿蒙样本验证；Linux glibc SDK 不能直接加载到 Android Bionic。

## 构建与验证

- Android 10 / API 29 以上、ARM64、USB Host/OTG；target/compile SDK 35，NDK 27.0.12077973，AGP 8.7.3，Kotlin 2.0.21。
- `assembleDebug lintDebug` 通过，0 个 Lint 错误、19 项警告，类别为已有权限版本提示、图标、中文文本、wake lock 与备份说明等。SDK XML 工具版本提示未阻止构建。
- CTest 15/15 通过；本次新增的取消超时、析构隔离、迟到排空、接收队列溢出及初始化错误覆盖包含在安卓 11 项用例内。
- 预览主机测试 5/5 通过：两路独立、迟到结果拒绝、双卡住任务有界、重连低帧号与旧 epoch、反复隐藏/重连不忘记旧实际任务。
- APK v2 签名有效；两份 ARM64 动态库的全部 LOAD 段均为 `0x4000` 对齐，`zipalign -c -P 16 -v 4` 通过；只依赖随包 libusb 与 Android 系统库。
- `CameraPreviewFrame` 构造函数真实 JVM 描述为 `(JJ[B[IIIDDLjava/lang/String;)V`，与 JNI 一致。

本次无安卓实机采集结果。编译和模拟测试不能证明具体手机供电、驱动等时支持、真实 JPEG/Bitmap、长期运行和息屏行为通过。

## 手机测试重点

先授权并连接 CS30，确认彩色/深度都有更新、格栅有实际变化，诊断显示 Android 授权 FD。FD 是 USB 上的原生传输入口，不是无线或另一套物理接口。

连续运行至少 30～60 分钟，比较初始与后段的收帧数、处理帧率、算法耗时、帧龄、预览彩色/深度帧号、任务数和超时数。分别验证断开后两路清空、重新连接、切后台/息屏再返回。供电不足时需要合适的外供电 Hub，软件不能补足相机用电。

每 5 秒输出的 Logcat 标签为 `LTCameraCapture`、`LTCameraGrid`、`LTCameraPreview`、`LTCameraDepthPixelMap`；`LingTouchCore` 中包含启动、USB 错误及 `LTCameraDepthNative` 原始深度摘要。深度摘要记录原始零值/范围内点数/最值，以及预览非黑像素数和灰度 hash；Bitmap 回读记录 `consistent=true/false`，用来区分原始深度全黑与显示问题。界面“复制诊断信息”包含实时诊断，但不代替历史 Logcat。
