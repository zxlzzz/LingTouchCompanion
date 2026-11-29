# 鸿蒙 USB 传输、恢复与长时测试

## 记录概览

| 字段 | 内容 |
| --- | --- |
| 记录类型 | 传输重构记录与验收说明 |
| 当时的时间 | 2026-11-23 日志分析；2026-11-24 方案实施与补充修复，具体时分未完整记录 |
| 依据/来源 | 本地 USB 日志分析、当前传输实现、主机故障注入和平台编译记录 |
| 需求 | 处理运行中断线、重连失败和预览延迟增加，同时支持深度和彩色 |
| 目的 | 减少界面线程负担，明确请求/连接资源所有权，为系统 USB IPC 路径提供原生 FD 替代方案 |
| 做了什么、修改了什么 | CameraWorker、ArkTS 控制器/消息门面、原生 FD 传输、取消/恢复、预览令牌与释放策略 |
| 解决了什么 | 修复已确认的取消与错误传递、回复丢失、退出清理等代码分支；系统/驱动故障未据此判定全部解决 |
| 验证与结论 | 本机编译及模拟回归通过；FD 双流、长期运行、前后台与插拔仍待平板验收 |
| 说明与边界 | 保持 SensorAdapter/modules.h、输入帧率、分辨率和算法阈值；默认仍使用系统 USB Worker 通道 |
| 本次文档整理 | 2026-11-24（Asia/Shanghai）；这是整理日期，不替代原始事件时间 |

---

本轮根据 2026-11-23 的取消失败、重连控制失败及预览变慢日志修改。日志表明系统 USB IPC 对象增长、请求提交耗时增加，不能据此认定三种故障都只有一个根因。下面的主机验证不等于平板验证。

## 实现位置与保持不变的内容

- `apps/harmony/entry/src/main/ets/workers/CameraWorker.ets` 独占相机原生 API 和 USB 控制器。系统授权、打开、提交、取消均在该 Worker 内；UI 不再注册第二个 USB 处理器。
- `apps/harmony/entry/src/main/ets/usb/Cs30Usb.ets` 保留原有连接/重启/停止调用，改为消息门面。状态与预览各至多一个未完成消息；预览 ArrayBuffer 转移所有权，不按相机每帧主动推送。
- `apps/harmony/entry/src/main/ets/usb/Cs30UsbController.ets` 串行控制连接；每次提交有会话号及请求号，重复回调不能错误扣减重新提交的请求。按 pipe + endpoint 匹配请求，在初始在途数以内有界重复取消，兼容单条取消及整端点取消；“已完成/不存在”不直接当作致命错误，也不据此清 pending。系统 closePipe 的非零返回同样视为关闭失败，保留旧 pipe 供清理重试。
- `apps/harmony/entry/src/main/cpp/harmony_fd_usb_transport.*` 通过已授权系统 pipe 获取 FD，排除 SDK 正错误码并验证/复制 FD，再以 libusb 包装；本地只关闭自己复制的 FD。系统 pipe 由 Worker 最后关闭。双流、标定和启动协议使用原有 Cs30CaptureSession。
- `apps/harmony/entry/src/main/cpp/harmony_usb_transport.*` 在系统操作超时后保留请求隔离，直到实际完成才允许下一条系统命令。原生 FD 路径也必须排空内核请求和事件循环后才能关闭；取消超时保留缓冲，禁止接口切换和重复开流。析构遇到未完成请求最多隔离一个原生队列，迟到回调排空后清理。
- `apps/harmony/entry/src/main/ets/camera/CameraPreview.ets` 与 `PreviewImage.ets` 用独立显示令牌关联每张图像。先解除界面绑定，再释放旧 PixelMap；旧会话/旧图像完成通知不能释放新图像。SDK 任务仍保持有界隔离，超时不会假装取消 Promise。

`core/include/lingtouch/modules.h` 整份保持不变。相机分辨率、输入帧率、算法阈值和页面按钮/样式不变；已完成的算法优化保留。恢复先停流排空、关闭旧连接，再重新枚举和授权检查、完整初始化。自动恢复只重试三次，退避 1/2/4 秒；首次中断与后续恢复错误分别保留。无实际取消回调时，软件不能安全强制复用旧连接。

## 两种构建

`apps/harmony/entry/src/main/ets/usb/CameraMessages.ets` 的 `USE_NATIVE_FD` 控制现有“连接相机”按钮使用哪条路径：

- `false`：系统 USB Worker 兼容包，仓库默认值。
- `true`：原生 FD 验证包，绕开每批 USB 数据的系统服务 IPC；与兼容包使用同一套双流/标定/算法。

两种构建都编译并打包独立共享库 `libusb-1.0.so`。其 LGPL-2.1 许可与源码位于 `perception/native/third_party/libusb/`，许可副本随 HAP rawfile 分发。可用 `-DLINGTOUCH_HARMONY_LIBUSB=OFF` 构建不含 FD 的版本，此时不要启用 `USE_NATIVE_FD`。

验证期间不在取流失败后自动跳换通道，以免混淆故障来源或在旧请求未结束时重开连接。两包标识和签名相同，应覆盖安装；查看诊断中的“通道：原生 FD”或“通道：系统 USB Worker”识别当前构建。切换构建前正常断开相机；旧系统请求无法结束时退出应用后再试。

## 主机验证

从仓库根运行已有 CMake 构建/ctest。新增 `test_harmony_fd_usb_transport` 用真实传输实现和模拟 libusb/系统边界检查 FD 所有权、部分提交失败、请求大小回退、错误包、取消缺回调、析构隔离和迟到清理；共享适配器测试另检查 20 秒系统请求超时后禁止越过未结束操作。

Node 22.13+ 可运行：

```text
node apps/harmony/tools/camera_host_test.js <绝对路径 entry.node> .
node apps/harmony/tools/napi_host_test.js <绝对路径 entry.node> .
node apps/harmony/tools/worker_host_test.js .
node apps/harmony/tools/preview_host_test.js .
node apps/harmony/tools/controller_fault_host_test.js .
node apps/harmony/tools/lifecycle_host_test.js <绝对路径 entry.node>
```

相机联调需分别使用标准 Node 与 `tools/ohos_napi_shim` 字节长度语义编译的插件。`UV_THREADPOOL_SIZE=1` 时运行 `control_pool_host_test.js <绝对路径 entry.node>`，检查控制操作不排在共享工作线程之后。Worker 消息测试使用模拟 Worker；预览 9000 帧使用虚拟时间，都不验证平板实际性能。

2026-11-24 的缺陷修复与两位独立代理的剩余风险分析见 [修复与复核记录](2026-11-24_harmony_camera_review.md)。本轮仅编译源码和原生库，未执行 HAP 打包或签名。后续生成安装包需用户明确要求。

## 平板验收（尚未完成）

1. 系统兼容包确认 Worker 能授权、深度和彩色首帧、标定、前后台/息屏行为；诊断出现“系统 USB Worker”。
2. 原生 FD 包确认获取到有效 FD、libusb 包装/claim/等时传输均成功，深度与彩色同时更新、算法接收帧持续增加；诊断出现“原生 FD”。仅 FD 非负不算通过。
3. 同一设备/Hub/线材下连续运行 1–2 小时，记录完整相机/预览计数、帧龄、处理耗时、应用内存和 usb_service IPC 对象数量。首次停顿保存时间及首次错误，再做恢复；不要先清日志。
4. 重复插拔 20 次，并检查授权拒绝、停止后重启、Hub 断电/恢复、前后台/息屏。确认没有双开连接、重复自动重连或不断增加的图像/请求资源。
5. FD 双流与长期测试通过后，才将仓库默认 `USE_NATIVE_FD` 切换为 true。当前没有相机接入平板，尚不能承诺驱动支持或长时故障已消失。

Worker 隔离可减轻主界面卡顿，但系统兼容路径仍使用系统 USB IPC，不能单靠 Worker 声称解决服务侧对象增长。原生 FD 路径是针对该开销的结构性替代，须以目标平板数据确认效果。
